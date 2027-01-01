#include "app.hpp"

#include <cstdlib>
#include <filesystem>

#include "settings.hpp"

#include <fcntl.h>
#include <malloc.h>
#include <poll.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <signal.h>
#include <sys/signalfd.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string_view>

using namespace std::chrono_literals;

Output::~Output() {
    dock.reset();
    desk.reset();
    catcher.reset();
    bar.reset();  // the surface must go before its monitor
}

namespace {
// NEWSHELL_TRACE=1 keeps a log of every Wayland message in ~/.cache/newshell/wayland-trace.log, so
// that a protocol error can be traced to the request that caused it. The file is rotated at 16 MB
// (the last two are kept), so the end of it is always the latest.
std::string tracePath() {
    const char* cache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    std::filesystem::path dir = cache && *cache ? std::filesystem::path(cache)
                                : home ? std::filesystem::path(home) / ".cache" : std::filesystem::path("/tmp");
    dir /= "newshell";
    std::error_code ignored;
    std::filesystem::create_directories(dir, ignored);
    return (dir / "wayland-trace.log").string();
}
void openTrace() {
    const std::string path = tracePath();
    const int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_APPEND | O_CLOEXEC, 0600);
    if (fd < 0) return;
    dup2(fd, STDERR_FILENO);
    close(fd);
}
void rotateTrace() {
    struct stat info {};
    if (fstat(STDERR_FILENO, &info) != 0 || info.st_size < 16 * 1024 * 1024) return;
    const std::string path = tracePath();
    std::error_code ignored;
    std::filesystem::rename(path, path + ".1", ignored);
    openTrace();
}
bool tracing = false;
int endPipe[2] = {-1, -1};  // the signals that end the shell, one byte each
}  // namespace

void App::reloadState() {
    lookTheme_.clear();  // the login screen may have just been set up
    Settings::get().reload();
    if (notifications_) {
        notifications_->reloadMuted();
        notificationsChanged();
    }
    if (wallpapers_) wallpapers_->reloadState();
    if (launcher_) launcher_->reloadPrefs();
    if (dockModel_) dockModel_->reload();
    if (agenda_) agenda_->reload();
    redrawAll();
}

App::App(bool atBottom) : atBottom_(atBottom) {
    // SIGUSR1 (pkill -USR1 NewShell) opens the wallpaper switcher. Blocked now, before any
    // thread exists, so that every thread has it blocked and it arrives on the descriptor.
    sigset_t usr1;
    sigemptyset(&usr1);
    sigaddset(&usr1, SIGUSR1);
    sigaddset(&usr1, SIGUSR2);
    sigaddset(&usr1, SIGRTMIN);      // opens the launcher
    sigaddset(&usr1, SIGRTMIN + 1);  // opens it on the clipboard history
    sigaddset(&usr1, SIGRTMIN + 2);  // opens the overview, or closes it
    sigaddset(&usr1, SIGRTMIN + 3);  // opens it, or goes on to the next window (Alt+Tab)
    sigaddset(&usr1, SIGRTMIN + 4);  // opens the screenshot overlay, or closes it
    sigaddset(&usr1, SIGRTMIN + 5);  // starts recording (the overlay opens), or stops it
    sigaddset(&usr1, SIGRTMIN + 6);  // a backup was restored from the command line: read it
    sigaddset(&usr1, SIGRTMIN + 7);  // game mode on, or off
    sigaddset(&usr1, SIGRTMIN + 8);  // caffeine on, or off
    sigaddset(&usr1, SIGRTMIN + 9);  // opens the launcher on the emoji
    sigaddset(&usr1, SIGRTMIN + 10);  // picks a colour
    sigaddset(&usr1, SIGRTMIN + 11);  // brighter
    sigaddset(&usr1, SIGRTMIN + 12);  // dimmer
    sigaddset(&usr1, SIGRTMIN + 14);  // the settings window
    sigaddset(&usr1, SIGRTMIN + 13);  // game mode while a program runs; its pid comes along
    pthread_sigmask(SIG_BLOCK, &usr1, nullptr);
    signalFd_ = signalfd(-1, &usr1, SFD_CLOEXEC | SFD_NONBLOCK);
    // Being ended is heard with a handler, not on the descriptor: a blocked SIGTERM would stay blocked in
    // the programs started from here, and a handler does not outlive exec.
    if (pipe2(endPipe, O_CLOEXEC | O_NONBLOCK) == 0) {
        struct sigaction action {};
        action.sa_handler = [](int which) {
            const int before = errno;
            const char byte = static_cast<char>(which);
            if (write(endPipe[1], &byte, 1) < 0) {}
            errno = before;
        };
        for (const int which : {SIGTERM, SIGINT, SIGHUP}) sigaction(which, &action, nullptr);
        endFd_ = endPipe[0];
    }
    recorder_ = std::make_unique<Recorder>();  // one that is already running is picked up
    if (std::getenv("NEWSHELL_TRACE") && !std::getenv("WAYLAND_DEBUG")) {
        tracing = true;
        openTrace();
        setenv("WAYLAND_DEBUG", "client", 1);
    }
    openDisplay();
    if (tracing) unsetenv("WAYLAND_DEBUG");  // programs started later must not inherit it

    try {
        bindGlobals();
        egl_ = std::make_unique<Egl>(display_);
        if (dmabufManager_ && dmabufVersion_ >= 4) {
            dmabuf_ = std::make_unique<DmaBufSupport>(dmabufManager_, egl_->display());
            dmabufManager_ = nullptr;  // dmabuf_ owns it now
        }
        wm_ = WindowManager::connect();
        if (wm_) std::fprintf(stderr, "window manager: %s\n", wm_->name());
        art_ = std::make_unique<ArtLoader>();
        media_ = Media::connect(*art_);
        audio_ = std::make_unique<Audio>();
        power_ = std::make_unique<Power>();
        tray_ = Tray::connect();
        bluetooth_ = Bluetooth::connect();
        wifi_ = Wifi::connect();
        lyrics_ = std::make_unique<Lyrics>();
        clipboard_ = std::make_unique<Clipboard>();
        words_ = std::make_unique<Words>();
        files_ = std::make_unique<Files>();
        trimAt_ = std::chrono::steady_clock::now() + 10s;  // what starting needed for a moment
        cameras_ = std::make_unique<Cameras>();
        weather_ = std::make_unique<Weather>();
        agenda_ = std::make_unique<Agenda>();
        wallpapers_ = std::make_unique<Wallpapers>();
        // The wallpaper theme from the start, so that nothing is drawn in the wrong colours first.
        wallpapers_->startFollowing();
        if (wallpapers_->takeSeed(themeSeed_)) {
            haveThemeSeed_ = true;
            themeDirty_ = true;
        }
        syncTheme(true);
        notifications_ = Notifications::connect();
        backdrops_ = std::make_unique<Backdrops>();
        logind_ = Logind::connect();
        polkit_ = Polkit::connect();
        links_ = Links::connect();
        drives_ = Drives::connect();
        ddc_ = std::make_unique<Ddc>();
        backlight_ = sys::readBacklight();
        idle_ = std::make_unique<Idle>(*this, idleNotifier_, outputPower_, input_ ? input_->seat() : nullptr, shm_);
        shareServer_ = std::make_unique<share::Server>();
        ready_ = true;
        displays_ = std::make_unique<Displays>(
            [] { return wl_display_connect(nullptr); },
            [this] {
                std::vector<Displays::Setup> list;
                if (!wm_) return list;
                for (const auto& output : wm_->outputs())
                    list.push_back({output.name, output.on, output.width, output.height, output.refresh, output.x, output.y, output.transform, output.scale});
                return list;
            });
        for (auto& output : outputs_) {
            output->catcher = std::make_unique<Catcher>(*this, *output);
            output->bar = std::make_unique<Bar>(*this, *output);
        }
        wallpapers_->setMonitors(outputNames());
        wallpapers_->restore();
        // Who has its turn before whom: what the later ones show comes from the earlier ones.
        watchSecurity();
        watchDevices();
        watchDay();
        watchModes();
        watchLook();
        watchMusic();
        watchPopups();
        watchDesktop();
        watchCapture();
        watchRest();
    } catch (...) {
        cleanup();
        throw;
    }
}

App::~App() { cleanup(); }

void App::cleanup() {
    if (look_.joinable()) look_.join();
    idle_.reset();  // the screens come on, if they were off
    prompt_.reset();
    polkit_.reset();
    shareAreas_.clear();
    share_.reset();
    shareFrames_.clear();
    shareServer_.reset();
    pickers_.clear();
    pickFrames_.clear();
    links_.reset();
    drives_.reset();
    phone_.reset();
    ddc_.reset();
    input_.reset();
    lock_.reset();  // its surfaces use EGL; the session stays locked if we were locking
    settingsWindow_.reset();
    displays_.reset();
    launcher_.reset();
    switcher_.reset();  // it uses EGL too
    overview_.reset();
    capture_.reset();
    scroll_.reset();
    freeze_.reset();
    liveShot_.reset();
    backdropCapture_.reset();
    windowCapture_.reset();
    panel_.reset();
    toasts_.reset();
    osd_.reset();
    song_.reset();
    menu_.reset();
    typing_.reset();
    outputs_.clear();  // bars use EGL, so they go first
    dockModel_.reset();
    deskFolder_.reset();
    notifications_.reset();
    bluetooth_.reset();
    wifi_.reset();
    lyrics_.reset();
    wallpapers_.reset();
    backdrops_.reset();
    logind_.reset();
    tray_.reset();
    audio_.reset();
    agenda_.reset();
    media_.reset();
    art_.reset();
    renderer_.reset();
    dmabuf_.reset();  // after every picture made of its buffers
    if (windowShell_) xdg_wm_base_destroy(windowShell_);
    if (windowExports_) hyprland_toplevel_export_manager_v1_destroy(windowExports_);
    if (screencopy_) zwlr_screencopy_manager_v1_destroy(screencopy_);
    if (virtualPointers_) zwlr_virtual_pointer_manager_v1_destroy(virtualPointers_);
    if (dmabufManager_) zwp_linux_dmabuf_v1_destroy(dmabufManager_);
    if (idleNotifier_) ext_idle_notifier_v1_destroy(idleNotifier_);
    if (shm_) wl_shm_destroy(shm_);
    if (sessionLocks_) ext_session_lock_manager_v1_destroy(sessionLocks_);
    closeDisplay();
    if (signalFd_ >= 0) close(signalFd_);
    signalFd_ = -1;
}

Bar* App::barFor(const wl_surface* surface) const {
    for (const auto& output : outputs_) {
        if (output->bar && output->bar->surface() == surface) return output->bar.get();
    }
    return nullptr;
}

PointerTarget* App::targetFor(const wl_surface* surface) const {
    if (lock_) {
        if (PointerTarget* target = lock_->targetFor(surface)) return target;
    }
    if (prompt_ && prompt_->surface() == surface) return prompt_.get();
    for (const auto& area : shareAreas_)
        if (area->surface() == surface) return area.get();
    if (share_ && share_->surface() == surface) return share_.get();
    if (menu_ && menu_->surface() == surface) return menu_.get();
    if (typing_ && typing_->surface() == surface) return typing_.get();
    for (const auto& output : outputs_) {
        if (output->dock && output->dock->surface() == surface) return output->dock.get();
        if (output->desk && output->desk->surface() == surface) return output->desk.get();
    }
    for (const auto& picker : pickers_)
        if (picker->surface() == surface) return picker.get();
    for (const auto& output : outputs_)
        if (output->catcher && output->catcher->surface() == surface) return output->catcher.get();
    if (panel_ && panel_->surface() == surface) return panel_.get();
    if (switcher_ && switcher_->surface() == surface) return switcher_.get();
    if (overview_ && overview_->surface() == surface) return overview_.get();
    if (capture_ && capture_->surface() == surface) return capture_.get();
    if (scroll_ && scroll_->surface() == surface) return scroll_.get();
    if (launcher_ && launcher_->surface() == surface) return launcher_.get();
    if (settingsWindow_ && settingsWindow_->surface() == surface) return settingsWindow_.get();
    if (toasts_ && toasts_->surface() == surface) return toasts_.get();
    if (song_ && song_->surface() == surface) return song_.get();
    return barFor(surface);
}

// What belongs to none of the parts, or has to come last.
void App::watchRest() {
    loop_.part<Clock>(clock_, [this](Clock& clock) {
        clock.acknowledge();
        redrawSoon();
    });
    loop_.watch([this] { return Loop::Watch{wm_ ? wm_->eventFd() : -1}; },
                [this] {
                    if (wm_ && wm_->handleEvents()) redrawSoon();
                });
    loop_.before([this] {
        if (tracing) {
            static auto lastCheck = std::chrono::steady_clock::now();
            const auto now = std::chrono::steady_clock::now();
            if (now - lastCheck > std::chrono::seconds(5)) {
                lastCheck = now;
                rotateTrace();
            }
        }
        if (tray_ && tray_->process()) redrawSoon();
    });
    loop_.service(tray_);
    loop_.watch([this] { return Loop::Watch{signalFd_}; }, [this] { readSignals(); });
    loop_.wait([this] { return input_ ? input_->repeatTimeout() : -1; });
    loop_.wait([this] { return trimAt_ ? millisecondsUntil(*trimAt_) : -1; });
    loop_.after([this] {
        if (input_) input_->repeatTick();
        // What a closing popup asked to be done once it is gone.
        for (auto& job : std::exchange(deferred_, {})) job();
        tickTrim();
    });
}

void App::run() {
    while (true) round();
}

void App::settle() {
    if (std::exchange(redraw_, false)) redrawAll();
}

// Monitors that idling switched off come on again first; then it ends as the signal asks.
void App::ended() {
    char which = 0;
    if (read(endPipe[0], &which, 1) != 1) return;
    idle_.reset();
    if (displays_) {
        displays_->goBack();  // a setup being tried is not left behind
        displays_->finish();
    }
    wl_display_roundtrip(display_);
    signal(which, SIG_DFL);
    raise(which);
}

// What key bindings and the command line ask for.
void App::readSignals() {
    signalfd_siginfo info;
    bool wantSwitcher = false, wantLock = false, wantLauncher = false, wantClipboard = false;
    bool wantOverview = false, wantCycle = false, wantCapture = false, wantRecord = false, wantReload = false, wantGame = false, wantAwake = false, wantEmoji = false, wantPick = false, wantSettings = false;
    int brighter = 0;
    while (read(signalFd_, &info, sizeof info) == static_cast<ssize_t>(sizeof info)) {
        if (info.ssi_signo == SIGUSR2) wantLock = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN)) wantLauncher = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 1)) wantClipboard = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 2)) wantOverview = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 3)) wantCycle = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 4)) wantCapture = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 5)) wantRecord = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 6)) wantReload = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 7)) wantGame = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 8)) wantAwake = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 9)) wantEmoji = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 10)) wantPick = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 11)) ++brighter;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 12)) --brighter;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 14)) wantSettings = true;
        else if (info.ssi_signo == static_cast<std::uint32_t>(SIGRTMIN + 13)) gameHold_.add(info.ssi_int);
        else wantSwitcher = true;
    }
    if (wantLock) lock();
    // Nothing opens over the lock screen or a password prompt.
    const bool free = !lock_ && !(prompt_ && prompt_->isOpen());
    if (wantSwitcher && free) openSwitcher("");
    if (wantLauncher && free) openLauncher("");
    if (wantClipboard && free) openLauncher("", ":clip");
    if (wantEmoji && free) openLauncher("", ":emoji");
    if (wantPick && free) openPicker();
    if (wantSettings && free) openSettings(true);
    if (brighter != 0) stepBrightness(brighter);
    if (wantOverview && free) openOverview(false);
    if (wantCycle && free) openOverview(true);
    if (wantCapture && free) openCapture();
    if (wantRecord && free) toggleRecording();
    if (wantGame) toggleGameMode();
    if (wantAwake) toggleCaffeine();
    if (wantReload) reloadState();
}

void App::tickTrim() {
    // When the last popup is gone, what it used (pictures, text, lists) is given back to the system a moment later:
    // the allocator keeps freed memory otherwise, and the shell would stay as big as its busiest moment.
    const bool popups = panel_ || settingsWindow_ || switcher_ || launcher_ || overview_ || capture_ || scroll_ || share_ || (windowCapture_ && !windowCapture_->idle()) || backdropCapture_;
    if (popups) {
        popupsWere_ = true;
        trimAt_.reset();
    } else if (popupsWere_) {
        popupsWere_ = false;
        trimAt_ = std::chrono::steady_clock::now() + 2s;
    }
    if (trimAt_ && std::chrono::steady_clock::now() >= *trimAt_) {
        trimAt_.reset();
        // Thumbnails beyond the dozen nearest the middle go; the allocator then gives their memory back.
        if (wallpapers_) wallpapers_->trimThumbnails(12);
        if (renderer_ && egl_ && egl_->makeCurrentSurfaceless()) renderer_->trimPictures(24);
        malloc_trim(0);
    }
}

Output* App::focusedOutput() const { return outputOrFirst(wm_ ? wm_->focusedMonitor() : std::string{}); }

Output* App::outputOrFirst(const std::string& name) const {
    for (const auto& output : outputs_)
        if (output->name == name) return output.get();
    return outputs_.empty() ? nullptr : outputs_.front().get();
}

std::vector<std::string> App::outputNames() const {
    std::vector<std::string> names;
    for (const auto& output : outputs_) {
        if (!output->name.empty()) names.push_back(output->name);
    }
    return names;
}

std::vector<std::pair<wl_output*, std::string>> App::outputHandles() const {
    std::vector<std::pair<wl_output*, std::string>> list;
    for (const auto& output : outputs_) list.emplace_back(output->handle, output->name);
    return list;
}

void App::redrawEverything() {
    redrawAll();
    if (switcher_) switcher_->requestRedraw();
    if (launcher_) launcher_->requestRedraw();
    if (overview_) overview_->requestRedraw();
    if (capture_) capture_->requestRedraw();
    if (prompt_) prompt_->requestRedraw();
    if (osd_) osd_->requestRedraw();
    if (toasts_) toasts_->requestRedraw();
    if (menu_) menu_->requestRedraw();
    dockChanged();
    deskChanged();
}

void App::redrawAll() {
    for (auto& output : outputs_) {
        if (output->bar) output->bar->requestRedraw();
    }
    if (panel_) panel_->requestRedraw();
    if (song_) song_->invalidate();
    if (lock_) lock_->redraw();
}

// What only the shell makes use of.
void App::offered(std::string_view interface, std::uint32_t name, std::uint32_t version) {
    const auto take = [&]<typename T>(T*& place, const wl_interface& type, std::uint32_t wanted) {
        if (interface != type.name) return false;
        place = static_cast<T*>(wl_registry_bind(registry_, name, &type, std::min(version, wanted)));
        return true;
    };
    if (take(shm_, wl_shm_interface, 1)) shmFormats_.attach(shm_);
    if (take(dmabufManager_, zwp_linux_dmabuf_v1_interface, 4)) dmabufVersion_ = std::min<std::uint32_t>(version, 4);
    if (take(windowShell_, xdg_wm_base_interface, 5)) {
        static const xdg_wm_base_listener listener = {
            .ping = [](void*, xdg_wm_base* shell, std::uint32_t serial) { xdg_wm_base_pong(shell, serial); },
        };
        xdg_wm_base_add_listener(windowShell_, &listener, nullptr);
    }
    take(windowExports_, hyprland_toplevel_export_manager_v1_interface, 2);
    take(screencopy_, zwlr_screencopy_manager_v1_interface, 3);
    if (version >= 2) take(virtualPointers_, zwlr_virtual_pointer_manager_v1_interface, 2);
    take(sessionLocks_, ext_session_lock_manager_v1_interface, 1);
    take(idleNotifier_, ext_idle_notifier_v1_interface, 1);
}

Monitor& App::newMonitor() { return *outputs_.emplace_back(std::make_unique<Output>()); }

void App::monitorCame(Monitor& monitor) {
    // One plugged in later gets its bar immediately.
    if (ready_) {
        auto& output = static_cast<Output&>(monitor);
        output.catcher = std::make_unique<Catcher>(*this, output);
        output.bar = std::make_unique<Bar>(*this, output);
    }
    if (lock_) lock_->addOutput(monitor.handle, monitor.name);
}

void App::monitorGone(std::uint32_t globalName) {
    std::erase_if(outputs_, [this, globalName](const auto& output) {
        if (output->globalName != globalName) return false;
        std::printf("%s: disconnected\n", output->name.c_str());
        if (lock_) lock_->removeOutput(output->handle);
        if (idle_) idle_->outputRemoved(output->handle);
        if (prompt_ && prompt_->outputName() == output->name) prompt_.reset();
        std::erase_if(pickers_, [&](const auto& picker) { return picker->outputName() == output->name; });
        std::erase_if(pickFrames_, [&](const auto& frame) { return frame.first == output->name; });
        // Drawing an area starts over from the dialog, which also brings the keyboard back.
        if (std::ranges::any_of(shareAreas_, [&](const auto& area) { return area->outputName() == output->name; })) {
            shareAreas_.clear();
            if (share_ && share_->outputName() != output->name) share_->hide(false);
        }
        std::erase_if(shareFrames_, [&](const auto& frame) { return frame.first == output->name; });
        if (share_ && share_->outputName() == output->name) endShare();
        if (ddc_) ddc_->look();
        if (menu_ && menu_->outputName() == output->name) menu_.reset();
        if (typing_ && typing_->outputName() == output->name) {
            deskState_.renaming.clear();
            typing_.reset();
        }
        if (deskKeyboard_ == output->name) deskKeyboard_.clear();
        if (panel_ && panel_->outputName() == output->name) panel_.reset();
        if (switcher_ && switcher_->outputName() == output->name) switcher_.reset();
        if (overview_ && overview_->outputName() == output->name) overview_.reset();
        if (capture_ && capture_->outputName() == output->name) capture_.reset();
        if (scroll_ && scroll_->outputName() == output->name) scroll_.reset();
        if (backdropCapture_ && backdropOutput_ == output->name) backdropCapture_.reset();
        if (launcher_ && launcher_->outputName() == output->name) launcher_.reset();
        if (toasts_ && toasts_->outputName() == output->name) toasts_.reset();
        if (song_ && song_->outputName() == output->name) song_.reset();
        if (osd_ && osd_->outputName() == output->name) osd_.reset();
        return true;
    });
}
