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
    if (!handle) return;
    if (wl_output_get_version(handle) >= WL_OUTPUT_RELEASE_SINCE_VERSION) {
        wl_output_release(handle);
    } else {
        wl_output_destroy(handle);
    }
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

// The compositor's globals, and what nothing works without.
void App::connectDisplay() {
    static const wl_registry_listener registryListener = {
        .global = onGlobal,
        .global_remove = onGlobalRemove,
    };
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &registryListener, this);

    // First roundtrip lists the globals, second delivers monitor names.
    if (wl_display_roundtrip(display_) < 0 || wl_display_roundtrip(display_) < 0)
        throw std::runtime_error("lost the Wayland connection during startup");

    if (input_) input_->attachClipboard(dataManager_);
    if (!compositor_) throw std::runtime_error("compositor is too old or missing wl_compositor");
    if (!layerShell_) throw std::runtime_error("compositor does not support wlr-layer-shell");
}

App::App(AsGreeter how) : atBottom_(false) {
    display_ = wl_display_connect(nullptr);
    if (!display_) throw std::runtime_error("cannot connect to a Wayland compositor");
    if (pipe2(endPipe, O_CLOEXEC | O_NONBLOCK) != 0) endPipe[0] = -1;
    try {
        connectDisplay();
        egl_ = std::make_unique<Egl>(display_);
        backdrops_ = std::make_unique<Backdrops>();
        if (how.preview) {
            // Set up or not, it looks as it would now.
            wm_ = WindowManager::connect();
            wallpapers_ = std::make_unique<Wallpapers>();
            wallpapers_->setMonitors(outputNames());
            wallpapers_->startFollowing();
            if (wallpapers_->takeSeed(themeSeed_)) haveThemeSeed_ = themeDirty_ = true;
            syncTheme(true);
        }
        greeter_ = std::make_unique<Greeter>(*this, how.preview);
        watchGreeter();
        ready_ = true;
    } catch (...) {
        cleanup();
        throw;
    }
}

// The login screen waits for the compositor, the clock, greetd and the wallpaper, and nothing else.
void App::watchGreeter() {
    loop_.part<Clock>(clock_, [this](Clock& clock) {
        clock.acknowledge();
        greeter_->redraw();
    });
    loop_.service<Backdrops>(backdrops_, [this](Backdrops& backdrops) {
        if (backdrops.collect()) greeter_->redraw();
    });
    loop_.service<Greeter>(greeter_, [](Greeter& greeter) { greeter.process(); });
    loop_.wait([this] { return input_ ? input_->repeatTimeout() : -1; });
    loop_.after([this] {
        greeter_->tick();
        if (input_) input_->repeatTick();
    });
}

void App::greet() {
    while (!greeter_->done()) round();
    // greetd starts the session once its greeter is gone, and that is the compositor.
    if (!greeter_->started()) return;
    ucred who{};
    socklen_t size = sizeof who;
    if (getsockopt(wl_display_get_fd(display_), SOL_SOCKET, SO_PEERCRED, &who, &size) == 0 && who.pid > 1) kill(who.pid, SIGTERM);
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
    }
    recorder_ = std::make_unique<Recorder>();  // one that is already running is picked up
    if (std::getenv("NEWSHELL_TRACE") && !std::getenv("WAYLAND_DEBUG")) {
        tracing = true;
        openTrace();
        setenv("WAYLAND_DEBUG", "client", 1);
    }
    display_ = wl_display_connect(nullptr);
    if (tracing) unsetenv("WAYLAND_DEBUG");  // programs started later must not inherit it
    if (!display_) throw std::runtime_error("cannot connect to a Wayland compositor");

    try {
        connectDisplay();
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
    greeter_.reset();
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
    egl_.reset();
    if (fractionalManager_) wp_fractional_scale_manager_v1_destroy(fractionalManager_);
    if (viewporter_) wp_viewporter_destroy(viewporter_);
    if (windowShell_) xdg_wm_base_destroy(windowShell_);
    if (cursorShapes_) wp_cursor_shape_manager_v1_destroy(cursorShapes_);
    if (focusGrabs_) hyprland_focus_grab_manager_v1_destroy(focusGrabs_);
    if (windowExports_) hyprland_toplevel_export_manager_v1_destroy(windowExports_);
    if (screencopy_) zwlr_screencopy_manager_v1_destroy(screencopy_);
    if (virtualPointers_) zwlr_virtual_pointer_manager_v1_destroy(virtualPointers_);
    if (dmabufManager_) zwp_linux_dmabuf_v1_destroy(dmabufManager_);
    if (idleNotifier_) ext_idle_notifier_v1_destroy(idleNotifier_);
    if (outputPower_) zwlr_output_power_manager_v1_destroy(outputPower_);
    if (shm_) wl_shm_destroy(shm_);
    if (sessionLocks_) ext_session_lock_manager_v1_destroy(sessionLocks_);
    if (dataManager_) wl_data_device_manager_destroy(dataManager_);
    if (layerShell_) zwlr_layer_shell_v1_destroy(layerShell_);
    if (compositor_) wl_compositor_destroy(compositor_);
    if (registry_) wl_registry_destroy(registry_);
    if (display_) wl_display_disconnect(display_);
    display_ = nullptr;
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
    if (greeter_) return greeter_->targetFor(surface);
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

void App::redrawIfAsked() {
    if (std::exchange(redraw_, false)) redrawAll();
}

void App::round() {
    if (tracing) {
        static auto lastCheck = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (now - lastCheck > std::chrono::seconds(5)) {
            lastCheck = now;
            rotateTrace();
        }
    }
    const auto lost = [] { throw std::runtime_error(std::format("Wayland connection closed: {}", std::strerror(errno))); };

    // sd-bus may hold messages it has already read or still has to send, so the services get a turn before
    // sleeping. This comes before preparing to read Wayland, because drawing must not happen in between.
    loop_.runBefore();
    redrawIfAsked();

    // libwayland's protocol for polling its socket together with other things.
    while (wl_display_prepare_read(display_) != 0) {
        if (wl_display_dispatch_pending(display_) < 0) lost();
    }
    short waylandEvents = POLLIN;
    if (wl_display_flush(display_) < 0) {
        if (errno == EAGAIN) {
            waylandEvents |= POLLOUT;  // send the rest once there is room
        } else if (errno != EPIPE) {   // on EPIPE, read the compositor's reason first
            wl_display_cancel_read(display_);
            lost();
        }
    }
    std::array<pollfd, 2> own{{{wl_display_get_fd(display_), waylandEvents, 0}, {endPipe[0], POLLIN, 0}}};
    if (!loop_.sleep(own)) {
        const int problem = errno;
        wl_display_cancel_read(display_);
        if (problem == EINTR) return;
        throw std::runtime_error(std::format("poll failed: {}", std::strerror(problem)));
    }
    if (char which = 0; own[1].revents & POLLIN && read(endPipe[0], &which, 1) == 1) end(which);
    if (own[0].revents & (POLLIN | POLLERR | POLLHUP)) {
        if (wl_display_read_events(display_) < 0) lost();
    } else {
        wl_display_cancel_read(display_);
    }
    if (wl_display_dispatch_pending(display_) < 0) lost();

    loop_.runArrived();
    redrawIfAsked();
    loop_.runAfter();
    redrawIfAsked();
}

// Monitors that idling switched off come on again first; then it ends as the signal asks.
void App::end(int signalNumber) {
    wl_display_cancel_read(display_);
    idle_.reset();
    if (displays_) {
        displays_->goBack();  // a setup being tried is not left behind
        displays_->finish();
    }
    wl_display_roundtrip(display_);
    signal(signalNumber, SIG_DFL);
    raise(signalNumber);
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

void App::onGlobal(void* data, wl_registry* registry, std::uint32_t name, const char* interface,
                   std::uint32_t version) {
    auto& app = *static_cast<App*>(data);
    const std::string_view iface = interface;
    const auto bind = [&](const wl_interface* type, std::uint32_t wanted) {
        return wl_registry_bind(registry, name, type, std::min(version, wanted));
    };

    if (iface == wl_compositor_interface.name) {
        app.compositor_ = static_cast<wl_compositor*>(bind(&wl_compositor_interface, 6));
    } else if (iface == zwlr_layer_shell_v1_interface.name) {
        app.layerShell_ =
            static_cast<zwlr_layer_shell_v1*>(bind(&zwlr_layer_shell_v1_interface, 4));
    } else if (iface == wp_viewporter_interface.name) {
        app.viewporter_ = static_cast<wp_viewporter*>(bind(&wp_viewporter_interface, 1));
    } else if (iface == wp_fractional_scale_manager_v1_interface.name) {
        app.fractionalManager_ = static_cast<wp_fractional_scale_manager_v1*>(
            bind(&wp_fractional_scale_manager_v1_interface, 1));
    } else if (iface == wp_cursor_shape_manager_v1_interface.name) {
        app.cursorShapes_ = static_cast<wp_cursor_shape_manager_v1*>(
            bind(&wp_cursor_shape_manager_v1_interface, 1));
    } else if (iface == hyprland_focus_grab_manager_v1_interface.name) {
        app.focusGrabs_ = static_cast<hyprland_focus_grab_manager_v1*>(
            bind(&hyprland_focus_grab_manager_v1_interface, 1));
    } else if (iface == wl_shm_interface.name) {
        app.shm_ = static_cast<wl_shm*>(bind(&wl_shm_interface, 1));
        app.shmFormats_.attach(app.shm_);
    } else if (iface == hyprland_toplevel_export_manager_v1_interface.name) {
        app.windowExports_ = static_cast<hyprland_toplevel_export_manager_v1*>(
            bind(&hyprland_toplevel_export_manager_v1_interface, 2));
    } else if (iface == zwp_linux_dmabuf_v1_interface.name) {
        app.dmabufManager_ = static_cast<zwp_linux_dmabuf_v1*>(bind(&zwp_linux_dmabuf_v1_interface, 4));
        app.dmabufVersion_ = std::min<std::uint32_t>(version, 4);
    } else if (iface == zwlr_screencopy_manager_v1_interface.name) {
        app.screencopy_ = static_cast<zwlr_screencopy_manager_v1*>(bind(&zwlr_screencopy_manager_v1_interface, 3));
    } else if (iface == zwlr_virtual_pointer_manager_v1_interface.name && version >= 2) {
        app.virtualPointers_ = static_cast<zwlr_virtual_pointer_manager_v1*>(bind(&zwlr_virtual_pointer_manager_v1_interface, 2));
    } else if (iface == ext_session_lock_manager_v1_interface.name) {
        app.sessionLocks_ = static_cast<ext_session_lock_manager_v1*>(
            bind(&ext_session_lock_manager_v1_interface, 1));
    } else if (iface == ext_idle_notifier_v1_interface.name) {
        app.idleNotifier_ = static_cast<ext_idle_notifier_v1*>(bind(&ext_idle_notifier_v1_interface, 1));
    } else if (iface == xdg_wm_base_interface.name) {
        static const xdg_wm_base_listener shellListener = {
            .ping = [](void*, xdg_wm_base* shell, std::uint32_t serial) { xdg_wm_base_pong(shell, serial); },
        };
        app.windowShell_ = static_cast<xdg_wm_base*>(bind(&xdg_wm_base_interface, 5));
        xdg_wm_base_add_listener(app.windowShell_, &shellListener, nullptr);
    } else if (iface == zwlr_output_power_manager_v1_interface.name) {
        app.outputPower_ =
            static_cast<zwlr_output_power_manager_v1*>(bind(&zwlr_output_power_manager_v1_interface, 1));
    } else if (iface == wl_data_device_manager_interface.name) {
        app.dataManager_ =
            static_cast<wl_data_device_manager*>(bind(&wl_data_device_manager_interface, 3));
    } else if (iface == wl_seat_interface.name && !app.input_) {
        // Created now so it hears the seat's first events.
        app.input_ = std::make_unique<Input>(
            app, static_cast<wl_seat*>(bind(&wl_seat_interface, 5)));
    } else if (iface == wl_output_interface.name) {
        static const wl_output_listener outputListener = {
            .geometry = [](void*, wl_output*, std::int32_t, std::int32_t, std::int32_t,
                           std::int32_t, std::int32_t, const char*, const char*, std::int32_t) {},
            .mode = [](void*, wl_output*, std::uint32_t, std::int32_t, std::int32_t,
                       std::int32_t) {},
            .done = [](void* d, wl_output*) { static_cast<Output*>(d)->app->monitorsChanged(); },
            .scale = [](void*, wl_output*, std::int32_t) {},
            .name = [](void* d, wl_output*, const char* n) { static_cast<Output*>(d)->name = n; },
            .description = [](void*, wl_output*, const char*) {},
        };
        auto output = std::make_unique<Output>();
        output->app = &app;
        output->globalName = name;
        output->handle = static_cast<wl_output*>(bind(&wl_output_interface, 4));
        wl_output_add_listener(output->handle, &outputListener, output.get());
        // A monitor plugged in later gets its bar immediately.
        if (app.ready_ && !app.greeter_) {
            output->catcher = std::make_unique<Catcher>(app, *output);
            output->bar = std::make_unique<Bar>(app, *output);
        }
        if (app.lock_) app.lock_->addOutput(output->handle, output->name);
        if (app.greeter_ && app.ready_) app.greeter_->addOutput(output->handle, output->name);
        app.outputs_.push_back(std::move(output));
    }
}

void App::onGlobalRemove(void* data, wl_registry*, std::uint32_t name) {
    auto& app = *static_cast<App*>(data);
    app.monitorsChanged();
    std::erase_if(app.outputs_, [&app, name](const auto& output) {
        if (output->globalName != name) return false;
        std::printf("%s: disconnected\n", output->name.c_str());
        if (app.greeter_) {
            app.greeter_->removeOutput(output->handle);
            return true;
        }
        if (app.lock_) app.lock_->removeOutput(output->handle);
        if (app.idle_) app.idle_->outputRemoved(output->handle);
        if (app.prompt_ && app.prompt_->outputName() == output->name) app.prompt_.reset();
        std::erase_if(app.pickers_, [&](const auto& picker) { return picker->outputName() == output->name; });
        std::erase_if(app.pickFrames_, [&](const auto& frame) { return frame.first == output->name; });
        // Drawing an area starts over from the dialog, which also brings the keyboard back.
        if (std::ranges::any_of(app.shareAreas_, [&](const auto& area) { return area->outputName() == output->name; })) {
            app.shareAreas_.clear();
            if (app.share_ && app.share_->outputName() != output->name) app.share_->hide(false);
        }
        std::erase_if(app.shareFrames_, [&](const auto& frame) { return frame.first == output->name; });
        if (app.share_ && app.share_->outputName() == output->name) app.endShare();
        if (app.ddc_) app.ddc_->look();
        if (app.menu_ && app.menu_->outputName() == output->name) app.menu_.reset();
        if (app.typing_ && app.typing_->outputName() == output->name) {
            app.deskState_.renaming.clear();
            app.typing_.reset();
        }
        if (app.deskKeyboard_ == output->name) app.deskKeyboard_.clear();
        if (app.panel_ && app.panel_->outputName() == output->name) app.panel_.reset();
        if (app.switcher_ && app.switcher_->outputName() == output->name) app.switcher_.reset();
        if (app.overview_ && app.overview_->outputName() == output->name) app.overview_.reset();
        if (app.capture_ && app.capture_->outputName() == output->name) app.capture_.reset();
        if (app.scroll_ && app.scroll_->outputName() == output->name) app.scroll_.reset();
        if (app.backdropCapture_ && app.backdropOutput_ == output->name) app.backdropCapture_.reset();
        if (app.launcher_ && app.launcher_->outputName() == output->name) app.launcher_.reset();
        if (app.toasts_ && app.toasts_->outputName() == output->name) app.toasts_.reset();
        if (app.song_ && app.song_->outputName() == output->name) app.song_.reset();
        if (app.osd_ && app.osd_->outputName() == output->name) app.osd_.reset();
        return true;
    });
}
