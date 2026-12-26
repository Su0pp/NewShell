#include "app.hpp"

#include "animated.hpp"
#include "steamicons.hpp"

#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>

#include "config.hpp"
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
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <format>
#include <iterator>
#include <stdexcept>
#include <string_view>

namespace {

using namespace std::chrono_literals;

// How often a moving progress bar is redrawn, and how often the position is
// checked, since not every player announces jumps.
constexpr auto tickInterval = 250ms;
constexpr auto wordTick = 80ms;  // while sung words light up
constexpr auto syncInterval = 5s;

}  // namespace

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
        ready_ = true;
    } catch (...) {
        cleanup();
        throw;
    }
}

// The login screen's own loop: the compositor, the clock, greetd and the wallpaper, nothing else.
void App::greet() {
    while (!greeter_->done()) {
        while (wl_display_prepare_read(display_) != 0)
            if (wl_display_dispatch_pending(display_) < 0) throw std::runtime_error("the compositor has gone away");
        wl_display_flush(display_);
        pollfd fds[] = {{wl_display_get_fd(display_), POLLIN, 0}, {clock_.fd(), POLLIN, 0}, {backdrops_->fd(), POLLIN, 0}, {greeter_->fd(), POLLIN, 0}};
        int timeout = greeter_->timeout();
        if (const int repeat = input_ ? input_->repeatTimeout() : -1; repeat >= 0) timeout = timeout < 0 ? repeat : std::min(timeout, repeat);
        if (poll(fds, std::size(fds), timeout) < 0 && errno != EINTR) {
            wl_display_cancel_read(display_);
            throw std::runtime_error("poll failed");
        }
        if (fds[0].revents) {
            if (wl_display_read_events(display_) < 0) throw std::runtime_error("the compositor has gone away");
        } else {
            wl_display_cancel_read(display_);
        }
        if (wl_display_dispatch_pending(display_) < 0) throw std::runtime_error("the compositor has gone away");
        if (fds[1].revents & POLLIN) {
            clock_.acknowledge();
            greeter_->redraw();
        }
        if (fds[2].revents & POLLIN && backdrops_->collect()) greeter_->redraw();
        if (fds[3].revents) greeter_->process();
        greeter_->tick();
        if (input_) input_->repeatTick();
    }
    // greetd starts the session once its greeter is gone, and that is the compositor.
    if (!greeter_->started()) return;
    ucred who{};
    socklen_t size = sizeof who;
    if (getsockopt(wl_display_get_fd(display_), SOL_SOCKET, SO_PEERCRED, &who, &size) == 0 && who.pid > 1) kill(who.pid, SIGTERM);
}

greeter::Look App::lookNow() const {
    greeter::Look look;
    const theme::Scheme scheme = theme::current();
    look.colours.resize(sizeof scheme / sizeof(float));
    std::memcpy(look.colours.data(), &scheme, sizeof scheme);
    if (!wallpapers_) return look;
    std::vector<std::string> monitors = outputNames();
    monitors.emplace_back();
    for (const std::string& name : monitors) {
        const std::string path = wallpapers_->current(name);
        if (path.empty()) continue;
        // Of a video or a GIF the still picture.
        std::error_code error;
        const std::string poster = Animated::kindByName(path) == Animated::Kind::None ? "" : Animated::posterFile(path);
        look.wallpapers[name] = !poster.empty() && std::filesystem::is_regular_file(poster, error) ? poster : path;
    }
    return look;
}

// Hands the colours and the wallpapers to the login screen, when there is one.
void App::shareLook() {
    if (fading_ || !wallpapers_) return;
    const theme::Scheme scheme = theme::current();
    const std::string colours(reinterpret_cast<const char*>(&scheme), sizeof scheme);
    if (lookFor_ == wallpapers_->revision() && lookTheme_ == colours) return;
    lookFor_ = wallpapers_->revision();
    lookTheme_ = colours;
    if (!greeter::wantsLook()) return;
    greeter::Look look = lookNow();
    // Copying a big picture takes a moment.
    if (look_.joinable()) look_.join();
    look_ = std::thread([look = std::move(look)] { greeter::writeLook(look); });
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

void App::run() {
    while (true) waitForEvents();
}

void App::waitForEvents() {
    if (tracing) {
        static auto lastCheck = std::chrono::steady_clock::now();
        const auto now = std::chrono::steady_clock::now();
        if (now - lastCheck > std::chrono::seconds(5)) {
            lastCheck = now;
            rotateTrace();
        }
    }
    const auto lost = [] {
        throw std::runtime_error(
            std::format("Wayland connection closed: {}", std::strerror(errno)));
    };

    // sd-bus may hold messages it has already read or still has to send, so it
    // gets a turn before sleeping. This comes before preparing to read Wayland,
    // because drawing must not happen in between.
    if (logind_ && logind_->process()) lock();
    if (idle_) {
        if (logind_ && logind_->takeWoke()) idle_->woke();
        idle_->update();
    }
    syncPrompt(polkit_ && polkit_->process());
    if (links_ && links_->process() && panel_) panel_->requestRedraw();
    checkDrives();
    checkPhone();
    tickPicker();
    flushBacklight();
    bool arrived = media_ && media_->process();
    arrived |= tray_ && tray_->process();
    if (bluetooth_ && bluetooth_->process()) {
        arrived = true;
        checkBluetooth();
    }
    arrived |= wifi_ && wifi_->process();
    if (lyrics_ && media_) {
        const Media::KaikuPlayers kaiku = media_->kaiku();
        kaikuShown_ = kaiku.shown;
        arrived |= lyrics_->setRunning(kaiku.running);
        arrived |= lyrics_->process();
    }
    if (arrived) redrawAll();
    if (media_ && media_->songChanged()) showSong();
    if (notifications_ && notifications_->process()) notificationsChanged();
    // The visualizer listens only while the shown player plays.
    updateGameMode();
    cava_.listen(media_ && media_->playing() && !gameOn_);
    cava_.update();
    audio_->update();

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

    pollfd fds[] = {
        {wl_display_get_fd(display_), waylandEvents, 0},
        {clock_.fd(), POLLIN, 0},
        // poll() skips a negative descriptor.
        {wm_ ? wm_->eventFd() : -1, POLLIN, 0},
        {art_->fd(), POLLIN, 0},
        {media_ ? media_->fd() : -1, media_ ? media_->events() : short{0}, 0},
        {cava_.fd(), POLLIN, 0},
        {audio_->fd(), POLLIN, 0},
        {tray_ ? tray_->fd() : -1, tray_ ? tray_->events() : short{0}, 0},
        {bluetooth_ ? bluetooth_->fd() : -1, bluetooth_ ? bluetooth_->events() : short{0}, 0},
        {night_.fd(), POLLIN, 0},
        {notifications_ ? notifications_->fd() : -1, notifications_ ? notifications_->events() : short{0}, 0},
        {wifi_ ? wifi_->fd() : -1, wifi_ ? wifi_->events() : short{0}, 0},
        {lyrics_ ? lyrics_->fd(0) : -1, POLLIN, 0},
        {lyrics_ ? lyrics_->fd(1) : -1, POLLIN, 0},
        {wallpapers_ ? wallpapers_->fd() : -1, POLLIN, 0},
        {signalFd_, POLLIN, 0},
        {backdrops_ ? backdrops_->fd() : -1, POLLIN, 0},
        {lock_ ? lock_->authFd() : -1, POLLIN, 0},
        {logind_ ? logind_->fd() : -1, logind_ ? logind_->events() : short{0}, 0},
        {clipboard_ ? clipboard_->fd(0) : -1, POLLIN, 0},
        {clipboard_ ? clipboard_->fd(1) : -1, POLLIN, 0},
        {words_ ? words_->fd() : -1, POLLIN, 0},
        {usb_.fd(), POLLIN, 0},
        {weather_ ? weather_->fd() : -1, POLLIN, 0},
        {polkit_ ? polkit_->fd() : -1, polkit_ ? polkit_->events() : short{0}, 0},
        {polkit_ ? polkit_->helperFd() : -1, POLLIN, 0},
        {endPipe[0], POLLIN, 0},
        {links_ ? links_->fd() : -1, links_ ? links_->events() : short{0}, 0},
        {drives_ ? drives_->fd() : -1, drives_ ? drives_->events() : short{0}, 0},
        {ddc_ ? ddc_->fd() : -1, POLLIN, 0},
        {idle_ ? idle_->fd() : -1, idle_ ? idle_->events() : short{0}, 0},
        {gameHold_.fd(), POLLIN, 0},  // seen by updateGameMode()
        {displays_ ? displays_->fd() : -1, POLLIN, 0},
        {deskFolder_ ? deskFolder_->fd() : -1, POLLIN, 0},
        {shareServer_ ? shareServer_->fd() : -1, POLLIN, 0},
        {shareServer_ ? shareServer_->clientFd() : -1, POLLIN, 0},
        {agenda_ ? agenda_->fd() : -1, POLLIN, 0},
        {files_ ? files_->fd() : -1, POLLIN, 0},
        {cameras_ ? cameras_->fd() : -1, POLLIN, 0},
        {phone_ ? phone_->fd() : -1, phone_ ? phone_->events() : short{0}, 0},
    };

    // Without a deadline the process sleeps until something happens.
    if (weather_) {
        const Settings& settings = Settings::get();
        weather_->update(settings.nightLatitude(), settings.nightLongitude(), settings.weather());
    }
    if (agenda_) agenda_->update();
    int timeout = media_ ? media_->timeout() : -1;
    const int trayWait = tray_ ? tray_->timeout() : -1;
    const int bluetoothWait = bluetooth_ ? bluetooth_->timeout() : -1;
    const int notificationWait = notifications_ ? notifications_->timeout() : -1;
    const int songWait = song_ ? song_->timeout() : -1;
    const int wifiWait = wifi_ ? wifi_->timeout() : -1;
    const int repeatWait = input_ ? input_->repeatTimeout() : -1;
    const int lyricsWait = lyrics_ ? lyrics_->timeout() : -1;
    const int clipboardWait = clipboard_ ? clipboard_->timeout() : -1;
    const int blinkWait = launcher_ ? launcher_->blinkWait() : -1;
    const int osdWait = osd_ ? osd_->timeout() : -1;
    int overviewWait = overview_ ? overview_->timeout() : -1;
    if (windowCapture_) {
        const int captureWait = windowCapture_->timeout();
        if (captureWait >= 0) overviewWait = overviewWait < 0 ? captureWait : std::min(overviewWait, captureWait);
    }
    if (backdropCapture_) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(backdropDeadline_ - std::chrono::steady_clock::now());
        const int wait = std::max(0, static_cast<int>(left.count()));
        overviewWait = overviewWait < 0 ? wait : std::min(overviewWait, wait);
    }
    {
        const int wait = captureWait();
        if (wait >= 0) overviewWait = overviewWait < 0 ? wait : std::min(overviewWait, wait);
    }
    const int sunWait = nightWait();
    const int powerWait = power_ ? power_->timeout() : -1;
    const int systemWait = sysmon_.timeout();
    const int linksWait = links_ ? links_->timeout() : -1;
    const int drivesWait = drives_ ? drives_->timeout() : -1;
    const int polkitWait = polkit_ ? polkit_->timeout() : -1;
    const int idleWait = idle_ ? idle_->timeout() : -1;
    const int weatherWait = weather_ ? weather_->timeout() : -1;
    const int themeWait = fading_ ? 16 : -1;
    int trimWait = -1;
    if (trimAt_) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(*trimAt_ - std::chrono::steady_clock::now());
        trimWait = std::max(0, static_cast<int>(left.count()));
    }
    const int ledWait = Settings::get().osdLockKeys() ? leds_.timeout() : -1;
    int glideWait = -1;  // hand-scrolled lyrics gliding back
    for (const auto& output : outputs_) {
        if (!output->bar) continue;
        const int wait = output->bar->glideWait();
        if (wait >= 0) glideWait = glideWait < 0 ? wait : std::min(glideWait, wait);
    }
    for (const int wait :
         {cava_.timeout(), audio_->timeout(), trayWait, bluetoothWait, notificationWait, songWait, wifiWait, repeatWait, lyricsWait, glideWait, clipboardWait, blinkWait, osdWait, ledWait, sunWait, powerWait, systemWait, themeWait, trimWait, overviewWait, weatherWait, polkitWait, idleWait, linksWait, drivesWait, brightnessWait(), phone_ ? phone_->timeout() : -1, shareWait(), iconWait(), agenda_ ? agenda_->timeout() : -1, gameHold_.timeout(), desktopWait(), displays_ ? displays_->timeout() : -1, configAt_ ? 50 : -1, settingsWindow_ ? settingsWindow_->blinkWait() : -1}) {
        if (wait >= 0) timeout = timeout < 0 ? wait : std::min(timeout, wait);
    }
    if (progressMoving()) {
        const auto now = std::chrono::steady_clock::now();
        if (!nextTick_) nextTick_ = now + currentTick();
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(*nextTick_ - now);
        const int wait = std::max(0, static_cast<int>(left.count()));
        timeout = timeout < 0 ? wait : std::min(timeout, wait);
    } else {
        nextTick_.reset();
    }

    if (poll(fds, std::size(fds), timeout) < 0) {
        wl_display_cancel_read(display_);
        if (errno == EINTR) return;
        throw std::runtime_error(std::format("poll failed: {}", std::strerror(errno)));
    }

    if (char which = 0; fds[26].revents & POLLIN && read(endPipe[0], &which, 1) == 1) {
        // Monitors that idling switched off come on again first; then it ends as the signal asks.
        wl_display_cancel_read(display_);
        idle_.reset();
        if (displays_) {
            displays_->goBack();  // a setup being tried is not left behind
            displays_->finish();
        }
        wl_display_roundtrip(display_);
        signal(which, SIG_DFL);
        raise(which);
    }
    if (fds[0].revents & (POLLIN | POLLERR | POLLHUP)) {
        if (wl_display_read_events(display_) < 0) lost();
    } else {
        wl_display_cancel_read(display_);
    }
    if (wl_display_dispatch_pending(display_) < 0) lost();

    bool changed = false;
    if (fds[1].revents & POLLIN) {
        clock_.acknowledge();
        changed = true;
    }
    if (fds[2].revents & (POLLIN | POLLERR | POLLHUP)) changed |= wm_->handleEvents();
    if (fds[3].revents & POLLIN) {
        if (art_->collect()) {
            changed = true;
            deskChanged();  // small pictures of files, and icons of games
            if (dockModel_) dockModel_->changed();
        }
        if (capture_) capture_->picturesChanged();
    }
    if (fds[6].revents & POLLIN) {
        changed |= audio_->collect();
        checkVolume();
    }
    if (fds[22].revents & POLLIN) checkUsb();
    if (fds[29].revents & POLLIN) {
        ddc_->acknowledge();
        if (panel_) panel_->requestRedraw();
    }
    if (fds[23].revents & POLLIN && weather_ && weather_->collect()) {
        redrawAll();
        if (launcher_ && launcher_->isOpen()) launcher_->placesChanged();
        changed = true;
    }
    if (fds[36].revents & POLLIN && agenda_ && agenda_->collect()) {
        redrawAll();
        if (launcher_ && launcher_->isOpen()) launcher_->calendarsChanged();
    }
    if (fds[37].revents & POLLIN && files_ && files_->collect() && launcher_ && launcher_->isOpen()) {
        launcher_->filesChanged();
        changed = true;
    }
    if (fds[38].revents & POLLIN && cameras_) cameras_->collect();
    checkInUse();
    checkAgenda();
    checkPower();
    checkDevices();
    checkSystem();
    checkLocks();
    if (osd_) {
        osd_->update();
        if (osd_->finished()) osd_.reset();
    }
    if (fds[9].revents & (POLLIN | POLLERR | POLLHUP) && night_.collect()) {
        changed = true;
        nightEnded();
    }
    updateNight();
    if (fds[14].revents & POLLIN && wallpapers_->collect() && switcher_) switcher_->thumbnailsChanged();
    checkWallpaperPlayers();
    if (palette::Seed seed; wallpapers_->takeSeed(seed)) {
        themeSeed_ = seed;
        haveThemeSeed_ = true;
        themeDirty_ = true;
    }
    syncTheme();
    shareLook();
    if (fds[15].revents & POLLIN) {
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
        if (wantReload) {
            reloadState();
            changed = true;
        }
    }
    if (clipboard_ && clipboard_->collect() && launcher_ && launcher_->isOpen()) {
        launcher_->clipboardChanged();
        changed = true;
    }
    if (words_ && words_->collect() && launcher_ && launcher_->isOpen()) {
        launcher_->wordsChanged();
        changed = true;
    }
    if (lockPending_) {
        lockPending_ = false;
        lock();
    }
    if (fds[16].revents & POLLIN && backdrops_->collect() && lock_) lock_->backdropsChanged();
    if (fds[17].revents & POLLIN && lock_) lock_->collectAuth();
    if (fds[25].revents & (POLLIN | POLLERR | POLLHUP) && polkit_ && polkit_->readHelper()) syncPrompt(true);
    if (lock_ && lock_->done()) {
        const bool wasLocked = lock_->locked();
        lock_.reset();
        if (logind_ && wasLocked) logind_->setLocked(false);
        flushDisplay();
        redrawAll();
    }
    // The D-Bus sockets are handled at the start of the next round.
    if (changed) redrawAll();
    if (fds[5].revents & (POLLIN | POLLERR | POLLHUP) && cava_.read()) {
        for (auto& output : outputs_) {
            if (output->bar) output->bar->levelsChanged();
        }
    }
    if (launcher_) launcher_->blinkTick();
    tickSettings();
    if (fds[33].revents & POLLIN && deskFolder_ && deskFolder_->process()) deskChanged();
    tickDesktop();
    if (shareServer_ && ((fds[34].revents | fds[35].revents) & (POLLIN | POLLHUP | POLLERR)))
        if (std::optional<share::Request> request = shareServer_->process()) beginShare(std::move(*request));
    tickShare();
    tickIcons();
    if (nextTick_ && std::chrono::steady_clock::now() >= *nextTick_) tickProgress();
    // A panel that has finished sliding out goes now, outside its own drawing.
    if (panel_ && panel_->finished()) {
        panel_.reset();
        redrawAll();
        notificationsChanged();  // toasts that waited for it can show now
    }
    for (auto& output : outputs_) {
        if (output->bar) output->bar->glideTick();
    }
    if (input_) input_->repeatTick();
    if (song_) song_->tick();
    if (prompt_ && prompt_->finished()) prompt_.reset();
    if (switcher_ && switcher_->finished()) switcher_.reset();
    if (launcher_ && launcher_->finished()) launcher_.reset();
    if (windowCapture_) {
        windowCapture_->tick();
        std::vector<WindowCapture::Result> pictures = windowCapture_->take();
        if (overview_ && !pictures.empty()) overview_->capturesArrived(std::move(pictures));
        else if (share_ && !pictures.empty()) share_->capturesArrived(pictures);
        else if (!pictures.empty())
            for (auto& output : outputs_)
                if (output->dock) output->dock->capturesArrived(pictures);
        const bool previews = std::ranges::any_of(outputs_, [](const auto& output) { return output->dock && output->dock->previewing(); });
        if (!overview_ && !backdropCapture_ && !share_ && !previews) windowCapture_->trim();  // the GPU memory goes back
    }
    tickCapture();
    if (backdropCapture_ && (backdropCapture_->finished() || std::chrono::steady_clock::now() >= backdropDeadline_))
        finishOverview();
    if (overview_) {
        overview_->tick();
        if (overview_->finished()) overview_.reset();
    }
    // What a closing popup asked to be done once it is gone.
    if (!deferred_.empty()) {
        auto work = std::move(deferred_);
        deferred_.clear();
        for (auto& job : work) job();
    }
    if (toasts_ && toasts_->finished()) toasts_.reset();
    if (song_ && song_->finished()) song_.reset();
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

bool App::progressMoving() const {
    return media_ && media_->playing() &&
           ((panel_ && panel_->showsProgress()) ||
            std::ranges::any_of(outputs_, [](const auto& output) {
                return output->bar && output->bar->showsProgress();
            }));
}

// Lit words need more frequent redraws than a progress bar does.
std::chrono::milliseconds App::currentTick() const {
    const bool card = panel_ && panel_->isOpen() && lyrics_ && lyrics_->wordTimed(kaikuShown_);
    const bool popup = std::ranges::any_of(
        outputs_, [](const auto& output) { return output->bar && output->bar->showsWords(); });
    return card || popup ? wordTick : tickInterval;
}

void App::tickProgress() {
    nextTick_.reset();
    const auto now = std::chrono::steady_clock::now();
    if (now - lastSync_ >= syncInterval) {
        lastSync_ = now;
        media_->syncPosition();
    }
    for (auto& output : outputs_) {
        if (output->bar && output->bar->showsProgress()) output->bar->requestRedraw();
    }
    if (panel_ && panel_->showsProgress()) panel_->requestRedraw();
}

void App::togglePanel(Output& output) {
    if (panel_) {
        if (panel_->outputName() == output.name) {
            if (panel_->isOpen()) {
                panel_->close();
            } else if (!panel_->closedByClickRecently()) {
                // The click that just closed it must not open it again.
                dismissBars();
                panel_->reopen();
            }
            return;
        }
        panel_.reset();  // it was on another monitor
    }
    dismissBars();
    // The list shows them now.
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
    panel_ = std::make_unique<Panel>(*this, output.handle, output.name);
    redrawAll();
}

void App::notificationsChanged() {
    // Toasts show while there is one to show and the control centre is away.
    const bool wanted = notifications_ && !panel_ && !notifications_->toasts().empty();
    if (wanted && !toasts_) {
        const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
        Output* chosen = nullptr;
        for (auto& output : outputs_) {
            if (!chosen || output->name == focused) chosen = output.get();
        }
        if (chosen) toasts_ = std::make_unique<Toasts>(*this, chosen->handle, chosen->name);
    } else if (toasts_) {
        toasts_->requestRedraw();
    }
    redrawAll();  // the hub button's dot
}

// ---- Night mode by the sun ------------------------------------------------------------

// NEWSHELL_NOW_OFFSET (seconds) shifts the time the sun is worked out for, for tests.
sun::Clock::time_point App::nightNow() const {
    static const long offset = [] {
        const char* text = std::getenv("NEWSHELL_NOW_OFFSET");
        return text ? std::atol(text) : 0L;
    }();
    return sun::Clock::now() + std::chrono::seconds(offset);
}

// Game mode follows a fullscreen window, or the hand. What it changes is read elsewhere (the wallpaper
// players, the visualizer); the springs are told here, and the memory the popups used is given back at once.
void App::updateGameMode() {
    const bool fullscreen = wm_ && wm_->focusedFullscreen() && !lock_;
    gameHold_.collect();
    if (!fullscreen && !gameHold_.active()) gameSuppressed_ = false;
    const bool automatic = ((Settings::get().gameModeAuto() && fullscreen) || gameHold_.active()) && !gameSuppressed_;
    const bool on = gameManual_ || automatic;
    if (on == gameOn_) return;
    gameOn_ = on;
    if (Notifications* notes = notifications()) {
        if (on && Settings::get().gameModeNotifications()) {
            notes->hold(true);
        } else if (!on) {
            const int held = notes->endHold();
            heldShown_ = held > 0;
            if (held > 0) {
                OsdEvent event{};
                event.kind = OsdEvent::Kind::Card;
                event.glyph = theme::glyphBell;
                event.title = "While you were playing";
                event.subtitle = held == 1 ? "1 notification" : std::format("{} notifications", held);
                event.on = true;
                showOsd(event);
            }
        }
    }
    std::fprintf(stderr, "game mode %s%s\n", on ? "on" : "off", on ? (gameManual_ ? " (by hand)" : gameHold_.active() ? " (a game asked for it)" : " (fullscreen window)") : "");
    Spring::setInstant(on);
    if (on) trimAt_ = std::chrono::steady_clock::now();
    redrawAll();
}

void App::toggleGameMode(bool announce) {
    if (gameOn_) {
        // Off, also when a fullscreen window or a game started it: it stays off until that is gone.
        gameManual_ = false;
        gameSuppressed_ = (wm_ && wm_->focusedFullscreen()) || gameHold_.active();
    } else {
        gameManual_ = true;
    }
    heldShown_ = false;
    updateGameMode();
    // The count of held notifications says enough that game mode is off.
    if (!announce || heldShown_) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = theme::glyphGamepad;
    event.title = "Game mode";
    event.subtitle = gameOn_ ? "On" : "Off";
    event.on = gameOn_;
    showOsd(event);
}

void App::toggleCaffeine(bool announce) {
    const bool want = !caffeine();
    const bool done = logind_ && logind_->setAwake(want);
    std::fprintf(stderr, "caffeine %s\n", done ? (want ? "on" : "off") : "unavailable");
    redrawAll();
    if (!announce) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = theme::glyphCoffee;
    event.title = "Caffeine";
    event.subtitle = !done ? "Not available" : caffeine() ? "On" : "Off";
    event.on = caffeine();
    showOsd(event);
}

void App::toggleNight() {
    const Settings& settings = Settings::get();
    const bool on = !night_.on();
    night_.set(on, settings.nightTemperature());
    if (settings.nightAuto()) {
        // Until the sun changes its mind: the tile is not undone a minute later.
        nightOverride_ = night_.on();
        nightFailures_ = 0;
        nightGaveUp_ = false;
    }
    redrawAll();
}

void App::nightEnded() {
    using namespace std::chrono_literals;
    // hyprsunset ends now and then by itself; while the sun asks for it, it is started again,
    // a little later each time, and given up on when it keeps ending.
    if (!Settings::get().nightAuto()) return;
    const auto now = std::chrono::steady_clock::now();
    if (nightStarted_ != std::chrono::steady_clock::time_point{} && now - nightStarted_ > 5min)
        nightFailures_ = 0;  // it had held on for a good while
    // NEWSHELL_NIGHT_FAST shortens the waits, for tests.
    static const bool fast = std::getenv("NEWSHELL_NIGHT_FAST") != nullptr;
    static constexpr std::chrono::milliseconds backoff[] = {1000ms, 3000ms, 10000ms, 30000ms, 60000ms, 60000ms};
    ++nightFailures_;
    if (nightFailures_ == 1) {
        if (const pid_t other = sys::runningHyprsunset(); other > 0)
            std::fprintf(stderr, "night mode: another hyprsunset is running (pid %d), which may be why: "
                                 "only one can hold the screen\n", static_cast<int>(other));
    }
    if (nightFailures_ > 6) {
        nightGaveUp_ = true;
        std::fprintf(stderr,
                     "night mode: hyprsunset keeps ending, so it is left off until the next sunrise or "
                     "sunset (or the tile is used). Its own words are in the state folder's hyprsunset.log\n");
        return;
    }
    const auto wait = backoff[static_cast<std::size_t>(nightFailures_ - 1)] / (fast ? 20 : 1);
    nightRetryAt_ = now + wait;
    std::fprintf(stderr, "night mode: trying hyprsunset again in %lld s\n",
                 static_cast<long long>(wait.count() / 1000));
}

void App::updateNight() {
    const Settings& settings = Settings::get();
    const NightPlan plan{settings.nightAuto(), settings.nightLatitude(), settings.nightLongitude(),
                         settings.nightTemperature()};
    const bool planChanged = !nightPlanKnown_ || !(plan == nightPlan_);
    const bool wasAutomatic = nightPlanKnown_ && nightPlan_.automatic;
    nightPlan_ = plan;
    nightPlanKnown_ = true;
    if (!plan.automatic) {
        nightNextKnown_ = false;
        nightOverride_.reset();
        // Turning the schedule off ends the tint it had made.
        if (wasAutomatic && night_.on()) {
            night_.set(false);
            redrawAll();
            if (panel_) panel_->requestRedraw();
        }
        return;
    }

    const auto now = nightNow();
    const bool due = nightNextKnown_ && nightNext_ && now >= *nightNext_;
    if (planChanged || !nightNextKnown_ || due) {
        if (due) nightOverride_.reset();  // a new sunrise or sunset: the sun decides again
        nightWanted_ = sun::isNight(now, plan.latitude, plan.longitude);
        nightNext_ = sun::nextChange(now, plan.latitude, plan.longitude);
        nightNextKnown_ = true;
        nightFailures_ = 0;
        nightGaveUp_ = false;
        nightRetryAt_ = {};
    }
    const bool wanted = nightOverride_.value_or(nightWanted_);
    const auto steady = std::chrono::steady_clock::now();
    bool changed = false;
    if (wanted && night_.on() && night_.kelvin() != plan.kelvin) {
        night_.retune(plan.kelvin);
        if (night_.on()) nightStarted_ = steady;
        changed = true;
    }
    if (wanted && !night_.on() && steady >= nightRetryAt_ && !nightGaveUp_) {
        if (night_.set(true, plan.kelvin)) {
            nightStarted_ = steady;
        } else {
            nightEnded();  // could not start it: the same waiting as when it ends
        }
        changed = true;
    } else if (!wanted && night_.on()) {
        night_.set(false);
        changed = true;
    }
    if (changed) {
        redrawAll();
        if (panel_) panel_->requestRedraw();
    }
}

int App::nightWait() const {
    if (!nightPlan_.automatic || !nightNextKnown_) return -1;
    using namespace std::chrono;
    int wait = -1;
    const auto add = [&](int ms) { wait = wait < 0 ? ms : std::min(wait, ms); };
    if (nightNext_) {
        const auto left = ceil<milliseconds>(*nightNext_ - nightNow());
        add(std::clamp(static_cast<int>(left.count()), 0, 3600 * 1000));
    }
    const bool wanted = nightOverride_.value_or(nightWanted_);
    if (wanted && !night_.on() && !nightGaveUp_) {
        const auto left = ceil<milliseconds>(nightRetryAt_ - steady_clock::now());
        add(std::max(0, static_cast<int>(left.count())));
    }
    return wait;
}

void App::showOsd(const OsdEvent& event) {
    if (lock_) return;  // the lock screen has its own indicators
    const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (!chosen || output->name == focused) chosen = output.get();
    }
    if (!chosen) return;
    if (osd_ && osd_->outputName() != chosen->name) osd_.reset();  // the focus moved
    if (!osd_) osd_ = std::make_unique<Osd>(*this, chosen->handle, chosen->name);
    osd_->show(event);
}

PowerState App::powerView() {
    PowerState view = power_ ? power_->state() : PowerState{};
    if (bluetooth_) {
        const BluetoothState bt = bluetooth_->state();
        for (const BluetoothState::Device& device : bt.devices) {
            if (!device.connected || device.battery < 0) continue;
            // The path ends in the address: /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF
            std::string address = device.path.substr(device.path.rfind('/') + 1);
            if (address.rfind("dev_", 0) == 0) address = address.substr(4);
            for (char& c : address) c = c == '_' ? ':' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            Peripheral item{address, device.name, device.icon, device.battery, false};
            const auto same = std::ranges::find_if(view.devices, [&](const Peripheral& other) { return other.key == address; });
            if (same != view.devices.end()) {
                same->name = item.name;
                same->icon = item.icon;
                same->percent = item.percent;
            } else {
                view.devices.push_back(std::move(item));
            }
        }
    }
    // A phone alone does not make a battery button for a computer that has none.
    if (phone_ && (view.available || !view.devices.empty())) {
        for (const PhoneDevice& device : phone_->state().devices) {
            if (!device.connected() || device.battery < 0) continue;
            const bool known = std::ranges::any_of(view.devices, [&](const Peripheral& other) { return other.name == device.name; });
            if (!known) view.devices.push_back({"phone:" + device.id, device.name, "phone", device.battery, device.charging});
        }
    }
    std::ranges::sort(view.devices, [](const Peripheral& a, const Peripheral& b) { return a.name < b.name; });
    return view;
}

// A device's battery running low gets a card, once at 20 % and once at 10 %, as the machine's does.
void App::checkDevices() {
    const PowerState view = powerView();
    std::map<std::string, int> seen;
    for (const Peripheral& device : view.devices) {
        const int level = device.charging || device.percent > 25 ? 100 : device.percent <= 10 ? 10 : device.percent <= 20 ? 20 : 100;
        const auto before = deviceWarned_.find(device.key);
        // A device met for the first time at a low level is warned about too (it just connected).
        const int warned = before == deviceWarned_.end() ? 100 : before->second;
        seen[device.key] = (device.percent > 25 || device.charging) ? 100 : std::min(warned, level);
        if (level >= warned || level == 100) continue;
        OsdEvent event{};
        event.kind = OsdEvent::Kind::Card;
        event.glyph = device.icon.empty() ? "\U000F008E" : osdBluetoothGlyph(device.icon);
        event.title = device.name + (level == 10 ? " battery very low" : " battery low");
        event.subtitle = std::format("{}% left", device.percent);
        event.on = false;
        showOsd(event);
    }
    deviceWarned_ = std::move(seen);
}

// The control centre's system card samples only while the panel is open.
void App::checkSystem() {
    if (!(panel_ && panel_->isOpen())) {
        sysmon_.watch(false);
        return;
    }
    if (sysmon_.update()) panel_->requestRedraw();
}

// Video and GIF wallpapers stand still while the screen is locked, and on battery when that is wanted;
// a player that cannot be started or has stopped is told in a card.
void App::checkWallpaperPlayers() {
    if (!wallpapers_) return;
    bool pause = lock_ != nullptr || gameOn_;
    if (!pause && power_ && Settings::get().wallpaperPauseBattery()) {
        const PowerState& state = power_->state();
        pause = state.available && state.status == PowerState::Status::Discharging;
    }
    wallpapers_->setPaused(pause);
    const std::string problem = wallpapers_->takeProblem();
    if (problem.empty()) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = "\U000F02E9";
    event.title = "Wallpaper";
    event.subtitle = problem;
    event.on = false;
    showOsd(event);
}

// Reads the battery when it is time; a bar follows, and a warning shows when it runs low.
void App::checkPower() {
    if (!power_ || !power_->update()) return;
    redrawAll();
    const PowerState& state = power_->state();
    if (!state.available || state.status != PowerState::Status::Discharging) {
        lowWarned_ = 100;  // plugged in again: the next drop warns again
        return;
    }
    // Once at 20 % and once at 10 %.
    const int level = state.percent <= 10 ? 10 : state.percent <= 20 ? 20 : 100;
    if (level >= lowWarned_) return;
    lowWarned_ = level;
    if (level == 100) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = "\U000F008E";
    event.title = level == 10 ? "Battery very low" : "Battery low";
    event.subtitle = std::format("{}% left", state.percent) +
                     (state.minutes >= 0 ? ", about " + durationText(state.minutes) : "");
    event.on = false;
    showOsd(event);
}

void App::checkVolume() {
    const AudioDevice* output = audio_ ? audio_->state().output() : nullptr;
    if (!output) {
        volumeSeen_.known = false;
        return;
    }
    const int percent = percentOf(output->level);
    const bool same = volumeSeen_.known && volumeSeen_.device == output->name;
    const bool changed = same && (percent != volumeSeen_.percent || output->muted != volumeSeen_.muted);
    volumeSeen_ = {true, output->name, percent, output->muted};
    if (!changed || !Settings::get().osdVolume()) return;
    // The control centre and the bar's audio popup show the volume themselves.
    if (panel_ && panel_->isOpen()) return;
    for (const auto& bar : outputs_) {
        if (bar->bar && bar->bar->audioOpen()) return;
    }
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Volume;
    event.level = output->level;
    event.muted = output->muted;
    showOsd(event);
}

void App::checkBluetooth() {
    if (!bluetooth_) return;
    const BluetoothState state = bluetooth_->state();
    if (!state.available) {
        connected_.clear();
        bluetoothKnown_ = false;
        return;
    }
    std::map<std::string, DeviceSeen> now;
    for (const auto& device : state.devices) {
        if (device.connected) now[device.path] = {device.name, device.icon};
    }
    if (bluetoothKnown_ && Settings::get().osdDevices()) {
        for (const auto& [path, device] : now) {
            if (connected_.contains(path)) continue;
            OsdEvent event{};
            event.glyph = osdBluetoothGlyph(device.icon);
            event.title = device.name;
            event.subtitle = "Connected";
            showOsd(event);
        }
        for (const auto& [path, device] : connected_) {
            if (now.contains(path)) continue;
            OsdEvent event{};
            event.glyph = osdBluetoothGlyph(device.icon);
            event.title = device.name;
            event.subtitle = "Disconnected";
            showOsd(event);
        }
    }
    connected_ = std::move(now);
    bluetoothKnown_ = true;
}

void App::checkUsb() {
    for (const UsbWatch::Event& event : usb_.read()) {
        if (!Settings::get().osdDevices()) continue;
        OsdEvent shown{};
        shown.glyph = theme::glyphUsb;
        shown.title = event.name;
        shown.subtitle = std::string(event.added ? "Connected" : "Disconnected");
        showOsd(shown);
    }
}

// ---- Brightness -------------------------------------------------------------------------------

std::optional<float> App::brightness(const std::string& output) const {
    const std::vector<Ddc::Monitor> monitors = ddc_ ? ddc_->monitors() : std::vector<Ddc::Monitor>{};
    const bool laptop = output.starts_with("eDP") || output.starts_with("LVDS");
    if (backlight_.available && (laptop || monitors.empty())) return backlight_.value;
    for (const Ddc::Monitor& monitor : monitors)
        if (monitor.connector == output) return monitor.level;
    if (!Settings::get().brightnessTogether()) return std::nullopt;
    if (backlight_.available) return backlight_.value;
    if (!monitors.empty()) return monitors.front().level;
    return std::nullopt;
}

void App::setBrightness(const std::string& output, float level) {
    level = std::clamp(level, 0.0f, 1.0f);
    const bool together = Settings::get().brightnessTogether();
    const bool laptop = output.starts_with("eDP") || output.starts_with("LVDS");
    if (backlight_.available && (together || laptop || !ddc_ || ddc_->monitors().empty())) {
        backlight_.value = level;
        backlightPending_ = true;
        flushBacklight();
    }
    if (ddc_) ddc_->set(together ? std::string{} : output, level);
}

void App::lookAtBrightness() {
    if (!backlightPending_) backlight_ = sys::readBacklight();
    if (ddc_) ddc_->look();
}

int App::brightnessWait() const {
    if (!backlightPending_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(backlightWritten_ + std::chrono::milliseconds(60) - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

// The backlight is set by a program, so while dragging it is run at most every so often and once more
// at the end.
void App::flushBacklight() {
    if (!backlightPending_ || brightnessWait() > 0) return;
    backlightPending_ = false;
    backlightWritten_ = std::chrono::steady_clock::now();
    const int percent = static_cast<int>(std::lround(std::max(backlight_.value, 0.01f) * 100));
    if (percent == backlightSent_) return;
    backlightSent_ = percent;
    sys::setBacklight(backlight_.value);
}

void App::stepBrightness(int direction) {
    const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
    const std::optional<float> before = brightness(focused);
    if (!before) {
        showOsd({OsdEvent::Kind::Card, "\U000F00DF", "Brightness cannot be set", "See the log for why", 0, false, false});
        return;
    }
    // To a round number, so that the steps up and down meet.
    const float level = std::clamp(std::round(*before * 20 + static_cast<float>(direction)) / 20, 0.0f, 1.0f);
    setBrightness(focused, level);
    if (panel_ && panel_->isOpen()) {
        panel_->requestRedraw();
        return;
    }
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Volume;
    event.glyph = "\U000F00DF";
    event.level = level;
    showOsd(event);
}

// ---- Drives -----------------------------------------------------------------------------------

void App::checkPhone() {
    if (Settings::get().phone() != (phone_ != nullptr) && !phoneTried_) {
        phoneTried_ = Settings::get().phone();  // without a session bus there is no point in trying again
        phone_ = phoneTried_ ? Phone::connect() : nullptr;
        redrawAll();
        if (panel_) panel_->requestRedraw();
    }
    if (!Settings::get().phone()) phoneTried_ = false;
    if (!phone_) return;
    if (phone_->process()) {
        redrawAll();  // its battery
        if (panel_) panel_->requestRedraw();
    }
    for (const Phone::Event& event : phone_->take()) {
        if (!event.folder.empty()) openFolder(event.folder);
        else showOsd({OsdEvent::Kind::Card, theme::glyphPhone, event.title, event.detail, 0, false, !event.bad});
    }
}

void App::checkDrives() {
    if (!drives_) return;
    // The buttons on a drive's notification.
    if (notifications_)
        for (const auto& [id, key] : notifications_->takeInvoked()) {
            const auto found = noteDrives_.find(id);
            if (found == noteDrives_.end()) continue;
            const auto [drive, volume] = found->second;
            if (key == "eject") drives_->eject(drive);
            else drives_->open(volume);
        }
    if (drives_->process() && panel_) panel_->requestRedraw();
    for (const Drives::Event& event : drives_->take()) {
        const auto withdraw = [&] {
            const auto note = driveNotes_.find(event.drive);
            if (note == driveNotes_.end()) return;
            if (notifications_) notifications_->withdraw(note->second);
            noteDrives_.erase(note->second);
            driveNotes_.erase(note);
            notificationsChanged();
        };
        switch (event.kind) {
            case Drives::Event::Kind::Arrived: {
                if (Settings::get().driveMount())
                    for (const Drives::Volume& volume : drives_->volumes())
                        if (volume.drive == event.drive && !volume.locked) drives_->open(volume.id, true);
                if (!notifications_) break;
                Notification note;
                note.app = "Drives";
                note.summary = event.name;
                note.body = event.detail;
                note.icon = notifications_->iconNamed("drive-removable-media-usb");
                note.actions = {{"default", "Open"}, {"open", "Open"}, {"eject", "Eject"}};
                const std::uint32_t id = notifications_->post(std::move(note), 8000);
                driveNotes_[event.drive] = id;
                noteDrives_[id] = {event.drive, event.volume};
                notificationsChanged();
                break;
            }
            case Drives::Event::Kind::Left: withdraw(); break;
            case Drives::Event::Kind::Open:
                openFolder(event.detail);
                if (panel_) panel_->close();
                break;
            case Drives::Event::Kind::Ejected:
                withdraw();
                showOsd({OsdEvent::Kind::Card, "\U000F01EA", event.name, "Safe to unplug", 0, false, true});
                break;
            case Drives::Event::Kind::Failed:
                showOsd({OsdEvent::Kind::Card, "\U000F01EA", event.name, event.detail, 0, false, false});
                break;
        }
    }
}

// ---- The colour picker ------------------------------------------------------------------------

void App::openPicker() {
    if (picking()) {
        pickerDone_ = true;
        return;
    }
    if (!screencopy_ || !shm_) {
        showOsd({OsdEvent::Kind::Card, "\U000F020A", "Cannot pick colours", "The compositor has no wlr-screencopy", 0, false, false});
        return;
    }
    bool popups = panel_ || launcher_ || switcher_ || overview_ || song_;
    for (const auto& output : outputs_)
        if (output->bar && output->bar->popupOpen()) popups = true;
    overview_.reset();
    backdropCapture_.reset();
    capture_.reset();
    clearForFullScreen();
    osd_.reset();
    pickWaiting_ = true;
    // As for a screenshot: popups on their way out are not part of the picture.
    pickAt_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(popups ? 320 : 0);
}

void App::tickPicker() {
    const auto now = std::chrono::steady_clock::now();
    if (pickerDone_) {
        pickerDone_ = pickWaiting_ = pickBlank_ = false;
        pickFrames_.clear();
        pickers_.clear();
        return;
    }
    if (pickWaiting_ && now >= pickAt_) {
        pickWaiting_ = false;
        for (const auto& output : outputs_) pickers_.push_back(std::make_unique<Picker>(*this, output->handle, output->name));
        pickBlank_ = true;
        pickAt_ = now + std::chrono::milliseconds(150);  // for the cursor to be gone
        return;
    }
    if (pickBlank_ && now >= pickAt_) {
        pickBlank_ = false;
        for (const auto& output : outputs_)
            pickFrames_.emplace_back(output->name, std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, output->handle));
        pickAt_ = now + std::chrono::milliseconds(1500);
    }
    if (pickFrames_.empty()) return;
    // All of them together, so that no monitor shows another's picker.
    if (now < pickAt_ && !std::ranges::all_of(pickFrames_, [](const auto& frame) { return frame.second->finished(); })) return;
    for (const auto& [name, frame] : pickFrames_) {
        if (!frame->finished() || !frame->frame().data) continue;
        const OutputCapture::Frame& f = frame->frame();
        std::shared_ptr<Image> picture = capture::toImage(f.data, f.width, f.height, f.stride, f.format, f.flipped, 16384, newImageId(), 1);
        for (const auto& picker : pickers_)
            if (picture && picker->outputName() == name) picker->show(std::move(picture));
    }
    pickFrames_.clear();
    std::erase_if(pickers_, [](const auto& picker) { return picker->hidesCursor(); });  // got no picture
    if (pickers_.empty()) showOsd({OsdEvent::Kind::Card, "\U000F020A", "Could not capture the screen", "", 0, false, false});
}

void App::pickedColour(const Colour& colour) {
    if (pickerDone_) return;
    const std::string written = colour.written(Settings::get().colorFormat());
    launchCommand({"wl-copy", "--", written});
    LauncherPrefs().recordColour(colour.hex());
    std::fprintf(stderr, "picked %s\n", colour.hex().c_str());
    OsdEvent event{};
    event.title = written;
    event.subtitle = "Copied";
    event.swatch = theme::Color{static_cast<float>(colour.r) / 255.0f, static_cast<float>(colour.g) / 255.0f, static_cast<float>(colour.b) / 255.0f, 1.0f};
    showOsd(event);
    pickerDone_ = true;
}

void App::checkLocks() {
    if (!Settings::get().osdLockKeys()) return;
    for (const auto& [key, on] : leds_.poll()) {
        OsdEvent event{};
        if (key == "caps") {
            event.glyph = theme::glyphCaps;
            event.title = "Caps Lock";
        } else if (key == "num") {
            event.glyph = theme::glyphNum;
            event.title = "Num Lock";
        } else {
            event.glyph = theme::glyphScroll;
            event.title = "Scroll Lock";
        }
        event.subtitle = on ? "On" : "Off";
        event.on = on;
        showOsd(event);
    }
}

void App::closePanel() {
    if (panel_) panel_->close();
}

std::vector<std::string> App::outputNames() const {
    std::vector<std::string> names;
    for (const auto& output : outputs_) {
        if (!output->name.empty()) names.push_back(output->name);
    }
    return names;
}

void App::openSwitcher(const std::string& requested) {
    std::string name = requested;
    if (name.empty() && wm_) name = wm_->focusedMonitor();
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (!chosen || output->name == name) chosen = output.get();
    }
    if (!chosen) return;
    launcher_.reset();
    if (switcher_) {
        if (switcher_->isOpen() && switcher_->outputName() == chosen->name) {
            switcher_->close();
            return;
        }
        switcher_.reset();
    }
    overview_.reset();
    backdropCapture_.reset();
    dismissBars();
    if (panel_) panel_->close();
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
    switcher_ = std::make_unique<Switcher>(*this, chosen->handle, chosen->name, outputNames());
    redrawAll();
}

void App::clearForFullScreen() {
    launcher_.reset();
    switcher_.reset();
    dismissBars();
    if (panel_) panel_->close();
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
}

void App::openOverview(bool cycle) {
    if (!wm_) {
        std::fprintf(stderr, "the overview needs Hyprland: it lists windows and workspaces through it\n");
        return;
    }
    if (backdropCapture_) {
        // Pressed again while the screen is being copied: that was a change of mind.
        if (!cycle) backdropCapture_.reset();
        return;
    }
    if (overview_) {
        if (overview_->isOpen()) {
            if (cycle) {
                overview_->cycle();
            } else {
                overview_->close();
            }
            return;
        }
        overview_.reset();
    }
    const std::string focused = wm_->focusedMonitor();
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (!chosen || output->name == focused) chosen = output.get();
    }
    if (!chosen) return;
    clearForFullScreen();
    captureWindows();
    if (screencopy_ && shm_) {
        // The desktop is copied first, while nothing of the overview is on it; the overview
        // opens when the copy is there (or after half a second without it).
        backdropCapture_ = std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, chosen->handle);
        backdropOutput_ = chosen->name;
        backdropDeadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        return;
    }
    overview_ = std::make_unique<Overview>(*this, chosen->handle, chosen->name, nullptr);
    redrawAll();
}

void App::finishOverview() {
    std::shared_ptr<const Image> backdrop;
    if (backdropCapture_->finished() && backdropCapture_->frame().data) {
        const OutputCapture::Frame& frame = backdropCapture_->frame();
        // Shrunk first and blurred small: the picture is stretched back up, which smooths it further.
        if (std::shared_ptr<Image> small = capture::toImage(frame.data, frame.width, frame.height, frame.stride,
                                                             frame.format, frame.flipped, 256, newImageId(), 1)) {
            capture::blur(*small, 3, 3);
            backdrop = std::move(small);
        }
    }
    backdropCapture_.reset();
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (output->name == backdropOutput_) chosen = output.get();
    }
    if (!chosen || lock_) return;
    overview_ = std::make_unique<Overview>(*this, chosen->handle, chosen->name, std::move(backdrop));
    redrawAll();
}

void App::toggleRecording() {
    if (recorder_) recorder_->look();  // one started from a key binding of its own counts too
    if (recording()) stopRecording();
    else openCapture(true);
}

void App::stopRecording() {
    if (recorder_) recorder_->stop();
}

std::optional<int> App::recordingSeconds() const {
    if (!recording()) return std::nullopt;
    return recorder_->seconds();
}

void App::openCapture(bool record) {
    if (scroll_) {
        scroll_->finish();  // the key again: that was the end of the page
        return;
    }
    if (capture_ && capture_->isOpen()) {
        capture_->close();  // the key again: a change of mind
        return;
    }
    if (pendingShot_) {
        // Waiting out a delay: pressed again, so it is called off.
        const bool wasRecording = pendingShot_->request.record;
        pendingShot_.reset();
        liveShot_.reset();
        showOsd({OsdEvent::Kind::Card, "\U000F0100", wasRecording ? "Recording cancelled" : "Screenshot cancelled", "", 0, false, false});
        return;
    }
    if (freeze_ || freezeWaiting_) {
        freeze_.reset();
        freezeWaiting_ = false;
        return;
    }
    if (!screencopy_ || !shm_) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Cannot take screenshots",
                 "The compositor has no wlr-screencopy", 0, false, false});
        return;
    }
    if (recorder_) recorder_->look();  // for the button: it starts a recording, or ends the one there is
    const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (!chosen || output->name == focused) chosen = output.get();
    }
    if (!chosen) return;
    bool popups = panel_ || launcher_ || switcher_ || overview_ || song_;
    for (const auto& output : outputs_)
        if (output->bar && output->bar->popupOpen()) popups = true;
    overview_.reset();
    backdropCapture_.reset();
    capture_.reset();
    clearForFullScreen();
    osd_.reset();  // not in the picture
    freezeOutput_ = chosen->name;
    freezeRecord_ = record;
    freezeWaiting_ = true;
    // Popups close with an animation: wait until it is over, or they are in the picture.
    freezeAt_ = std::chrono::steady_clock::now() + (popups ? std::chrono::milliseconds(320) : std::chrono::milliseconds(0));
}

void App::finishCaptureFreeze() {
    std::unique_ptr<OutputCapture> done = std::move(freeze_);
    if (!done || !done->finished() || !done->frame().data) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    const OutputCapture::Frame& frame = done->frame();
    std::shared_ptr<Image> picture = capture::toImage(frame.data, frame.width, frame.height, frame.stride, frame.format,
                                                      frame.flipped, 16384, newImageId(), 1);
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (output->name == freezeOutput_) chosen = output.get();
    }
    if (!picture || !chosen || lock_) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    // The windows on show on this monitor, topmost first, in the monitor's own coordinates.
    std::vector<CaptureWindow> windows;
    if (wm_) {
        std::string active;
        for (const WindowManager::Space& space : wm_->spaces())
            if (space.active && space.monitor == freezeOutput_) active = space.name;
        int originX = 0, originY = 0;
        for (const WindowManager::Screen& screen : wm_->screens())
            if (screen.name == freezeOutput_) {
                originX = screen.x;
                originY = screen.y;
            }
        std::vector<WindowManager::Client> clients = wm_->clients(true);
        std::ranges::stable_sort(clients, [](const WindowManager::Client& a, const WindowManager::Client& b) {
            if (a.floating != b.floating) return a.floating;
            return a.focusOrder < b.focusOrder;
        });
        for (const WindowManager::Client& client : clients) {
            if (!client.placed || client.monitor != freezeOutput_ || client.workspace != active || client.width <= 0 || client.height <= 0) continue;
            windows.push_back({client.title.empty() ? client.appId : client.title,
                               {static_cast<float>(client.x - originX), static_cast<float>(client.y - originY),
                                static_cast<float>(client.width), static_cast<float>(client.height)}});
        }
    }
    capture_ = std::make_unique<CaptureOverlay>(*this, chosen->handle, chosen->name, std::move(picture), std::move(windows), freezeRecord_);
}

void App::announceShot(const shot::Saved& saved) {
    if (!saved.error.empty()) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Screenshot failed", saved.error, 0, false, false});
        return;
    }
    std::string title = saved.saved && saved.copied ? "Screenshot saved and copied"
                        : saved.saved               ? "Screenshot saved"
                                                    : "Screenshot copied";
    std::string name = saved.path.empty() ? std::string{} : saved.path.substr(saved.path.find_last_of('/') + 1);
    showOsd({OsdEvent::Kind::Card, "\U000F0100", title, name, 0, false, true});
}

void App::deliverShot(const Image& picture, const CaptureOverlay::Request& request) {
    if (request.surfaceWidth <= 0) return;
    const float scale = static_cast<float>(picture.size) / request.surfaceWidth;
    const Rect& a = request.area;
    const int x = static_cast<int>(std::lround(a.x * scale)), y = static_cast<int>(std::lround(a.y * scale));
    const int w = static_cast<int>(std::lround(a.width * scale)), h = static_cast<int>(std::lround(a.height * scale));
    if (request.ocr) {
        const shot::OcrStart start = shot::ocrStart(picture, x, y, w, h, request.marks, scale);
        if (start.out.empty()) {
            showOsd({OsdEvent::Kind::Card, "\U000F113D", "Cannot read the text", start.error, 0, false, false});
            return;
        }
        ocrOut_ = start.out;
        ocrDeadline_ = std::chrono::steady_clock::now() + std::chrono::seconds(60);
        ocrNext_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(150);
        return;
    }
    announceShot(shot::write(picture, x, y, w, h, request.copy, request.save, request.marks, scale));
}

void App::tickOcr() {
    if (ocrOut_.empty()) return;
    const auto now = std::chrono::steady_clock::now();
    if (now < ocrNext_) return;
    ocrNext_ = now + std::chrono::milliseconds(150);
    const shot::OcrResult result = shot::ocrPoll(ocrOut_);
    if (!result.done) {
        if (now >= ocrDeadline_) {
            ocrOut_.clear();
            showOsd({OsdEvent::Kind::Card, "\U000F113D", "Reading the text took too long", "", 0, false, false});
        }
        return;
    }
    ocrOut_.clear();
    if (!result.error.empty()) {
        showOsd({OsdEvent::Kind::Card, "\U000F113D", "Cannot read the text", result.error, 0, false, false});
        return;
    }
    // The first line is what the card shows.
    std::string first;
    std::size_t letters = 0;
    for (const char c : result.text)
        if (!std::isspace(static_cast<unsigned char>(c))) ++letters;
    for (const char c : result.text) {
        if (c == '\n' && !first.empty()) break;
        if (c != '\n') first += c;
    }
    if (first.size() > 80) {
        std::size_t cut = 80;
        while (cut > 0 && (static_cast<unsigned char>(first[cut]) & 0xc0) == 0x80) --cut;  // not inside a character
        first = first.substr(0, cut) + "…";
    }
    if (letters == 0) showOsd({OsdEvent::Kind::Card, "\U000F113D", "No text found", "", 0, false, false});
    else showOsd({OsdEvent::Kind::Card, "\U000F113D", "Text copied", first, 0, false, true});
}

void App::startScroll(const CaptureOverlay::Request& request, const std::string& output, const std::shared_ptr<const Image>& frozen) {
    wl_output* handle = nullptr;
    for (const auto& one : outputs_)
        if (one->name == output) handle = one->handle;
    if (!handle || !frozen || frozen->pixels.empty() || request.surfaceWidth <= 0) return;
    if (scrollSaved_.valid()) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "The last one is still being saved", "", 0, false, false});
        return;
    }
    ScrollCapture::Request wanted;
    wanted.area = request.area;
    wanted.surfaceWidth = request.surfaceWidth;
    wanted.surfaceHeight = request.surfaceHeight;
    wanted.copy = request.copy;
    wanted.save = request.save;
    scroll_ = std::make_unique<ScrollCapture>(
        *this, handle, output, wanted, *frozen,
        [this, handle] { return std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, handle); }, virtualPointers_);
}

void App::tickScroll() {
    if (scroll_) {
        scroll_->tick();
        if (scroll_->cancelled()) {
            scroll_.reset();
        } else if (scroll_->done()) {
            const std::shared_ptr<Image> picture = scroll_->take();
            const bool copy = scroll_->request().copy, save = scroll_->request().save;
            scroll_.reset();
            // A long page takes seconds to pack, and the shell goes on meanwhile.
            scrollSaved_ = std::async(std::launch::async, [picture, copy, save] {
                return shot::write(*picture, 0, 0, picture->size, picture->height ? picture->height : picture->size, copy, save);
            });
            showOsd({OsdEvent::Kind::Card, "\U000F0100", "Saving the page", std::format("{} \u00d7 {}", picture->size, picture->height ? picture->height : picture->size), 0, false, true});
        }
    }
    if (scrollSaved_.valid() && scrollSaved_.wait_for(std::chrono::seconds(0)) == std::future_status::ready) announceShot(scrollSaved_.get());
}

void App::carryOutShot(const CaptureOverlay::Request& request, const std::shared_ptr<const Image>& frozen) {
    if (request.scroll) {
        startScroll(request, capture_ ? capture_->outputName() : freezeOutput_, frozen);
        return;
    }
    if (request.record && request.delay <= 0) {
        startRecording(request, capture_ ? capture_->outputName() : freezeOutput_);
        return;
    }
    if (request.delay <= 0) {
        if (frozen) deliverShot(*frozen, request);
        return;
    }
    PendingShot pending;
    pending.request = request;
    pending.output = capture_ ? capture_->outputName() : freezeOutput_;
    pending.at = std::chrono::steady_clock::now() + std::chrono::seconds(request.delay);
    pendingShot_ = std::move(pending);
}

void App::startRecording(const CaptureOverlay::Request& request, const std::string& output) {
    if (!recorder_) return;
    // The area is in the monitor's pixels; the recorder wants the desktop's.
    std::optional<Rect> area;
    const bool whole = request.area.width >= request.surfaceWidth - 1 && request.area.height >= request.surfaceHeight - 1;
    if (!whole) {
        Rect rect = request.area;
        if (wm_)
            for (const WindowManager::Screen& screen : wm_->screens())
                if (screen.name == output) {
                    rect.x += static_cast<float>(screen.x);
                    rect.y += static_cast<float>(screen.y);
                }
        area = rect;
    }
    const std::string program = Recorder::choose(Settings::get().captureRecorder());
    const std::string problem = recorder_->start(program, output, area, request.audioDesktop, request.audioMic);
    if (!problem.empty()) {
        showOsd({OsdEvent::Kind::Card, "\U000F044A", "Cannot record", problem, 0, false, false});
        return;
    }
    redrawAll();
}

void App::tickRecorder() {
    if (!recorder_) return;
    if (recorder_->tick()) {
        redrawAll();
        if (capture_) capture_->requestRedraw();
    }
    if (const std::optional<Recorder::Ended> ended = recorder_->takeEnded()) {
        redrawAll();
        if (ended->ok) {
            const std::string name = ended->path.substr(ended->path.find_last_of('/') + 1);
            showOsd({OsdEvent::Kind::Card, "\U000F0381", "Recording saved",
                     Recorder::format(ended->seconds) + "  ·  " + name, 0, false, true});
        } else {
            showOsd({OsdEvent::Kind::Card, "\U000F044A", "Recording failed", ended->log.empty() ? "No file was written" : ended->log, 0,
                     false, false});
        }
    }
}

void App::finishLiveShot(bool ok) {
    const PendingShot pending = *pendingShot_;
    std::unique_ptr<OutputCapture> done = std::move(liveShot_);
    pendingShot_.reset();
    if (!ok || !done || !done->finished() || !done->frame().data) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    const OutputCapture::Frame& frame = done->frame();
    std::shared_ptr<Image> picture = capture::toImage(frame.data, frame.width, frame.height, frame.stride, frame.format,
                                                      frame.flipped, 16384, newImageId(), 1);
    if (!picture || pending.request.surfaceWidth <= 0) {
        showOsd({OsdEvent::Kind::Card, "\U000F0100", "Could not capture the screen", "", 0, false, false});
        return;
    }
    deliverShot(*picture, pending.request);
}

void App::tickCapture() {
    tickRecorder();
    tickScroll();
    tickOcr();
    const auto now = std::chrono::steady_clock::now();
    const auto handleOf = [&](const std::string& name) -> wl_output* {
        for (auto& output : outputs_)
            if (output->name == name) return output->handle;
        return nullptr;
    };
    if (freezeWaiting_ && now >= freezeAt_) {
        freezeWaiting_ = false;
        if (wl_output* handle = handleOf(freezeOutput_)) {
            freeze_ = std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, handle);
            freezeDeadline_ = now + std::chrono::milliseconds(1500);
        }
    }
    if (freeze_ && (freeze_->finished() || now >= freezeDeadline_)) finishCaptureFreeze();
    if (capture_) {
        capture_->tick();
        if (std::optional<CaptureOverlay::Request> request = capture_->takeRequest()) {
            carryOutShot(*request, capture_->frozen());
        }
        if (capture_->finished()) capture_.reset();
    }
    if (pendingShot_) {
        PendingShot& pending = *pendingShot_;
        if (!pending.started) {
            const int left = static_cast<int>(std::ceil(std::chrono::duration<double>(pending.at - now).count()));
            if (left > 0 && left != pending.shownSecond) {
                pending.shownSecond = left;
                showOsd({OsdEvent::Kind::Card, "\U000F13AB", (pending.request.record ? "Recording in " : "Capturing in ") + std::to_string(left), "", 0, false, true});
            }
            if (now >= pending.at) {
                pending.started = true;
                osd_.reset();  // gone before the picture is taken
                pending.liveAt = now + std::chrono::milliseconds(250);
            }
        } else if (pending.request.record) {
            if (now >= pending.liveAt) {
                const CaptureOverlay::Request request = pending.request;
                const std::string output = pending.output;
                pendingShot_.reset();
                startRecording(request, output);
            }
        } else if (!liveShot_ && now >= pending.liveAt) {
            if (wl_output* handle = handleOf(pending.output)) {
                liveShot_ = std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, handle);
                pending.deadline = now + std::chrono::milliseconds(2000);
            } else {
                finishLiveShot(false);
            }
        } else if (liveShot_ && (liveShot_->finished() || now >= pending.deadline)) {
            finishLiveShot(liveShot_->finished());
        }
    }
}

int App::captureWait() const {
    const auto now = std::chrono::steady_clock::now();
    int wait = -1;
    const auto soon = [&](std::chrono::steady_clock::time_point at) {
        const int ms = std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(at - now).count()));
        wait = wait < 0 ? ms : std::min(wait, ms);
    };
    if (freezeWaiting_) soon(freezeAt_);
    if (pickWaiting_ || pickBlank_ || !pickFrames_.empty()) soon(pickAt_);
    if (pickerDone_) soon(now);
    if (freeze_) soon(freezeDeadline_);
    if (capture_) {
        const int own = capture_->timeout();
        if (own >= 0) wait = wait < 0 ? own : std::min(wait, own);
    }
    if (!ocrOut_.empty()) soon(ocrNext_);
    if (scroll_) wait = wait < 0 ? scroll_->timeout() : std::min(wait, scroll_->timeout());
    if (scrollSaved_.valid()) soon(now + std::chrono::milliseconds(50));
    if (recorder_) {
        const int own = recorder_->timeout();
        if (own >= 0) wait = wait < 0 ? own : std::min(wait, own);
    }
    if (pendingShot_) {
        const PendingShot& pending = *pendingShot_;
        if (!pending.started) soon(now + std::chrono::milliseconds(100));
        else if (!liveShot_) soon(pending.liveAt);
        else soon(pending.deadline);
    }
    return wait;
}

void App::closeLauncher() {
    if (launcher_) launcher_->close();
}

std::shared_ptr<const Image> App::steamIcon(const std::string& game, bool& settled) {
    // The one Steam installed, the one it knows (here or on its server), and what else it has of the game.
    if (std::shared_ptr<const Image> icon = bigIcon("steam_icon_" + game)) return icon;
    if (const std::string url = steamIconUrl(game); !url.empty()) {
        if (std::shared_ptr<const Image> icon = art_->get(url)) {
            if (icon->size >= smallestLarge) return icon;
            // Some games have only a tiny one: their cover looks better.
            const std::shared_ptr<const Image> other = bigAppIcon("steam_app_" + game);
            return other && other->size > icon->size ? other : icon;
        }
        // Not to be had at the moment (the network may come up after the shell): asked again later, a few times.
        settled = false;
        if (!art_->loading(url)) {
            const auto now = std::chrono::steady_clock::now();
            IconRetry& retry = iconRetries_[url];
            if (retry.at == std::chrono::steady_clock::time_point{}) {
                retry.at = now + std::chrono::seconds(std::min(20 << retry.tries, 1200));
            } else if (now >= retry.at) {
                retry.at = {};
                ++retry.tries;
                art_->retry(url);
                art_->get(url);
            }
            if (retry.tries >= 8) settled = true;
        }
    }
    return bigAppIcon("steam_app_" + game);
}

namespace {

std::string smallLetters(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// What people call a program: the Name of the entry that starts it, else what it calls itself.
std::string knownName(const std::vector<DesktopApp>& apps, const std::string& binary, const std::string& application, const std::string& id) {
    std::string program = smallLetters(binary);
    if (program.starts_with(".")) program.erase(0, 1);
    for (const char* ending : {"-wrapped", ".bin", "-bin"})
        if (program.ends_with(ending)) program.resize(program.size() - std::strlen(ending));
    for (const DesktopApp& app : apps) {
        const std::string entry = smallLetters(app.id);
        if (!id.empty() && entry == smallLetters(id)) return app.name;
        if (program.empty()) continue;
        std::string command = app.exec.substr(0, app.exec.find(' '));
        command = smallLetters(command.substr(command.rfind('/') + 1));
        if (entry == program || entry.ends_with("." + program) || command == program) return app.name;
    }
    // What the sound and video libraries inside a program say says nothing.
    const std::string said = smallLetters(application);
    const bool vague = said.empty() || said.starts_with("webrtc") || said.starts_with("chromium") || said.starts_with("pipewire") || said.starts_with("alsa") || said.starts_with("recordstream");
    if (!vague) return application;
    if (program.empty() || program == "pipewire" || program == "wireplumber" || program == "electron") return "An app";
    program[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(program[0])));
    return program;
}

}  // namespace

void App::checkInUse() {
    const bool wanted = Settings::get().privacyPill() && audio_ && cameras_;
    const std::vector<AudioListener> listeners = wanted ? audio_->state().listeners : std::vector<AudioListener>{};
    const std::vector<Cameras::User> users = wanted ? cameras_->users() : std::vector<Cameras::User>{};
    if (listeners == listenersSeen_ && users == camerasSeen_) return;
    listenersSeen_ = listeners;
    camerasSeen_ = users;
    const std::vector<DesktopApp> apps = listeners.empty() && users.empty() ? std::vector<DesktopApp>{} : scanApplications();
    const auto describe = [&](const std::vector<std::string>& names, bool muted) {
        BarState::InUse use;
        use.shown = !names.empty();
        use.muted = muted;
        std::vector<std::string> once;
        for (const std::string& name : names)
            if (std::ranges::find(once, name) == once.end()) once.push_back(name);
        for (std::size_t i = 0; i < once.size() && i < 3; ++i) use.names += (i ? ", " : "") + once[i];
        if (once.size() > 3) use.names += " and " + std::to_string(once.size() - 3) + " more";
        return use;
    };
    std::vector<std::string> names;
    bool muted = !listeners.empty();
    for (const AudioListener& listener : listeners) {
        names.push_back(knownName(apps, listener.binary, listener.application, listener.id));
        muted = muted && listener.muted;
    }
    microphone_ = describe(names, muted);
    names.clear();
    for (const Cameras::User& user : users) names.push_back(knownName(apps, user.program, "", ""));
    camera_ = describe(names, false);
    redrawAll();
}

std::shared_ptr<const Image> App::entryIcon(const DesktopApp& entry, bool& settled) {
    settled = true;
    std::shared_ptr<const Image> icon;
    const std::string game = steamGameIn(entry.exec);
    // An icon someone picked for it stays.
    if (!game.empty() && (entry.icon.empty() || entry.icon == "steam" || entry.icon == "steam_icon_" + game)) icon = steamIcon(game, settled);
    if (!icon) icon = bigIcon(entry.icon);
    if (!icon && !entry.id.empty()) icon = bigAppIcon(entry.id);
    return icon;
}

void App::openFolder(const std::string& path) {
    // The system's choice if that is a file manager, else the one started most from here.
    const std::string usual = usualFolderProgram();
    const LauncherPrefs prefs;
    std::optional<DesktopApp> chosen;
    for (DesktopApp& app : scanApplications()) {
        if (!app.fileManager) continue;
        if (app.id == usual) {
            chosen = std::move(app);
            break;
        }
        if (!chosen || prefs.frecency(app.id) > prefs.frecency(chosen->id)) chosen = std::move(app);
    }
    if (!chosen || !launchApplication(*chosen, path)) launchCommand({"xdg-open", path});
}

void App::openLauncher(const std::string& requested, const std::string& query) {
    std::string name = requested;
    if (name.empty() && wm_) name = wm_->focusedMonitor();
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (!chosen || output->name == name) chosen = output.get();
    }
    if (!chosen) return;
    if (launcher_) {
        if (launcher_->isOpen()) {
            // The same key again closes; a different one switches over.
            if (query.empty() || launcher_->query().starts_with(query)) launcher_->close();
            else launcher_->show(query);
            return;
        }
        launcher_.reset();
    }
    overview_.reset();
    capture_.reset();
    backdropCapture_.reset();
    dismissBars();
    if (panel_) panel_->close();
    switcher_.reset();
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
    launcher_ = std::make_unique<Launcher>(*this, chosen->handle, chosen->name, query.empty() ? query : query + " ");
    redrawAll();
}

void App::dismissBars() {
    for (auto& output : outputs_) {
        if (output->bar) output->bar->dismiss();
    }
}

void App::lock() {
    if (lock_) {
        // Already locked; a sleep that was waiting for the lock may go ahead.
        if (lock_->locked() && logind_) logind_->setLocked(true);
        return;
    }
    if (!sessionLocks_) {
        std::fprintf(stderr, "cannot lock: the compositor does not support ext-session-lock-v1\n");
        return;
    }
    // Nothing of the shell stays open above the lock.
    dismissBars();
    panel_.reset();
    switcher_.reset();
    overview_.reset();
    capture_.reset();
    scroll_.reset();
    freeze_.reset();
    freezeWaiting_ = false;
    pendingShot_.reset();
    liveShot_.reset();
    backdropCapture_.reset();
    launcher_.reset();
    if (notifications_) notifications_->hideAllToasts();
    toasts_.reset();
    song_.reset();
    menu_.reset();
    deskState_.renaming.clear();
    typing_.reset();
    prompt_.reset();  // a question that waits is asked again after unlocking
    pickers_.clear();
    pickFrames_.clear();
    pickWaiting_ = pickBlank_ = false;
    try {
        lock_ = std::make_unique<Lock>(*this);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "cannot lock: %s\n", error.what());
        lock_.reset();
    }
    redrawAll();
}

// Password prompts wait while the screen is locked: nobody could answer them there.
void App::syncPrompt(bool changed) {
    const bool wanted = polkit_ && polkit_->current() && !lock_;
    if (!wanted) {
        if (prompt_) prompt_->close();
        return;
    }
    if (prompt_) {
        if (!prompt_->isOpen()) prompt_->reopen();
        else if (changed) prompt_->changed();
        return;
    }
    const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
    Output* chosen = nullptr;
    for (auto& output : outputs_)
        if (!chosen || output->name == focused) chosen = output.get();
    if (!chosen) return;
    // It takes the keyboard, so nothing else of the shell that wants it stays open.
    clearForFullScreen();
    if (overview_) overview_->close();
    capture_.reset();
    pickers_.clear();
    pickFrames_.clear();
    pickWaiting_ = pickBlank_ = false;
    prompt_ = std::make_unique<Prompt>(*this, chosen->handle, chosen->name);
}

void App::lockReached() {
    if (logind_) logind_->setLocked(true);
}

std::vector<std::pair<wl_output*, std::string>> App::outputHandles() const {
    std::vector<std::pair<wl_output*, std::string>> list;
    for (const auto& output : outputs_) list.emplace_back(output->handle, output->name);
    return list;
}

void App::dismissPopups() {
    if (greeter_) {
        greeter_->escape();
        return;
    }
    if (lock_) {
        lock_->clear();
        return;
    }
    if (prompt_ && prompt_->isOpen()) {
        prompt_->dismiss();
        syncPrompt(true);
        return;
    }
    if (!shareAreas_.empty()) {
        shareAreas_.clear();
        if (share_) share_->hide(false);
        return;
    }
    if (share_ && share_->isOpen()) {
        share_->escape();
        return;
    }
    if (picking()) {
        closePicker();
        return;
    }
    if (menu_ && menu_->isOpen()) {
        menu_->close();
        return;
    }
    if (typing_) {
        if (Desk* desk = deskOn(typing_->outputName())) desk->escape();
        return;
    }
    if (settingsWindow_ && settingsKeyboard_) {
        settingsWindow_->dismiss();
        return;
    }
    if (launcher_) launcher_->dismiss();
    if (switcher_) switcher_->dismiss();
    if (overview_) overview_->dismiss();
    if (capture_) capture_->dismiss();
    if (scroll_ && !launcher_ && !switcher_ && !overview_ && !panel_) scroll_->cancel();
    if (panel_) panel_->dismiss();
    for (auto& output : outputs_) {
        if (output->bar) output->bar->dismiss();
    }
    if (Desk* desk = deskOn(deskKeyboard_)) desk->escape();
}

void App::openSettings(bool toggle) {
    if (!windowShell_ || lock_) return;
    if (settingsWindow_) {
        // A window that is open somewhere else comes to the front; the compositor finds it.
        if (toggle && settingsKeyboard_) {
            settingsWindow_->close();
            return;
        }
        if (wm_) {
            for (const auto& client : wm_->clients())
                if (client.appId == SettingsWindow::appId) wm_->focusClient(client.address);
        }
        return;
    }
    closePanel();
    if (displays_) displays_->look();
    settingsWindow_ = std::make_unique<SettingsWindow>(*this);
}

void App::forgetDisplays() {
    if (!displays_) return;
    displays_->forget();
    // The compositor has to notice first that this let go of the monitors.
    configAt_ = std::chrono::steady_clock::now() + 250ms;
}

void App::settingChanged(const std::string& key) {
    if (key.starts_with("clipboard")) clipboard_->applyLimits();
    redrawAll();
}

void App::keyboardMoved(const wl_surface* surface) {
    std::string desktop;
    for (const auto& output : outputs_)
        if (output->desk && surface && output->desk->surface() == surface) desktop = output->name;
    if (desktop != deskKeyboard_) {
        Desk* before = deskOn(deskKeyboard_);
        deskKeyboard_ = desktop;
        if (before) before->keyboard(false);
    }
    const bool here = settingsWindow_ && surface && settingsWindow_->surface() == surface;
    if (here == settingsKeyboard_) return;
    settingsKeyboard_ = here;
    if (settingsWindow_) settingsWindow_->keyboard(here);
}

// The monitors' setup and the window that shows it.
void App::tickSettings() {
    if (displays_) {
        displays_->process();
        if (wm_ && wm_->takeReloaded()) displays_->configReloaded();
        displays_->tick();
        if (configAt_ && std::chrono::steady_clock::now() >= *configAt_) {
            configAt_.reset();
            if (wm_) wm_->reloadConfig();
            displays_->lookSoon();
        }
    }
    if (!settingsWindow_) return;
    if (settingsWindow_->closed()) {
        settingsKeyboard_ = false;
        settingsWindow_.reset();
        trimAt_ = std::chrono::steady_clock::now() + 2s;
        return;
    }
    static unsigned settingsSeen = 0;
    const unsigned revision = displays_ ? displays_->revision() : 0;
    const bool counting = displays_ && displays_->state() == Displays::State::Trial;
    if (revision != displaysSeen_ || Settings::get().revision() != settingsSeen || counting) {
        displaysSeen_ = revision;
        settingsSeen = Settings::get().revision();
        settingsWindow_->refresh();
    }
    settingsWindow_->blinkTick();
}

void App::typed(const KeyPress& press) {
    if (greeter_) {
        greeter_->typed(press);
        return;
    }
    if (lock_) {
        lock_->typed(press);
        return;
    }
    if (prompt_ && prompt_->isOpen()) {
        prompt_->typed(press);
        return;
    }
    if (!shareAreas_.empty()) {
        for (const auto& area : shareAreas_) area->typed(press);  // only one has an area
        return;
    }
    if (share_ && share_->isOpen()) {
        share_->typed(press);
        return;
    }
    if (!pickers_.empty()) {
        // The one the pointer is on; the keyboard may be with another.
        for (const auto& picker : pickers_)
            if (picker->pointed() || picker == pickers_.back()) {
                picker->typed(press);
                break;
            }
        return;
    }
    if (menu_ && menu_->isOpen()) {
        menu_->typed(press);
        return;
    }
    if (typing_) {
        if (Desk* desk = deskOn(typing_->outputName())) desk->typed(press);
        return;
    }
    if (settingsWindow_ && settingsKeyboard_) {
        settingsWindow_->typed(press);
        return;
    }
    if (launcher_ && launcher_->isOpen()) {
        launcher_->typed(press);
        return;
    }
    if (switcher_ && switcher_->isOpen()) {
        switcher_->typed(press);
        return;
    }
    if (overview_ && overview_->isOpen()) {
        overview_->typed(press);
        return;
    }
    if (capture_ && capture_->isOpen()) {
        capture_->typed(press);
        return;
    }
    if (scroll_) {
        scroll_->typed(press);
        return;
    }
    if (panel_) {
        panel_->typed(press);
        return;
    }
    if (Desk* desk = deskOn(deskKeyboard_)) desk->typed(press);
}

// ---- What to share with an app ---------------------------------------------------------

void App::beginShare(share::Request request) {
    // Behind the lock screen nobody is there to answer.
    if (lock_ || outputs_.empty()) {
        shareServer_->answer("");
        return;
    }
    const auto now = std::chrono::steady_clock::now();
    bool popups = panel_ || launcher_ || switcher_ || overview_ || song_ || capture_;
    for (const auto& output : outputs_)
        if (output->bar && output->bar->popupOpen()) popups = true;
    overview_.reset();
    backdropCapture_.reset();
    capture_.reset();
    clearForFullScreen();
    shareRequest_ = std::move(request);
    shareWaiting_ = true;
    shareAt_ = now + std::chrono::milliseconds(popups ? 320 : 0);
}

void App::endShare() {
    if (shareServer_) shareServer_->answer("");
    shareAreas_.clear();
    share_.reset();
    shareFrames_.clear();
    shareRequest_.reset();
    shareWaiting_ = false;
    shareAnswer_.clear();
}

int App::iconWait() const {
    int wait = -1;
    for (const auto& [url, retry] : iconRetries_) {
        if (retry.tries >= 8 || retry.at == std::chrono::steady_clock::time_point{}) continue;
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(retry.at - std::chrono::steady_clock::now()).count();
        // One that nobody shows any more is not waited for over and over.
        const int ms = static_cast<int>(std::max<std::int64_t>(left, 0));
        if (left > -1000) wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

void App::tickIcons() {
    const auto now = std::chrono::steady_clock::now();
    bool due = false;
    for (auto& [url, retry] : iconRetries_)
        if (retry.tries < 8 && retry.at != std::chrono::steady_clock::time_point{} && now >= retry.at && !retry.told) due = retry.told = true;
        else if (now < retry.at) retry.told = false;
    if (!due) return;
    deskChanged();
    if (dockModel_) dockModel_->changed();
    redrawAll();
}

int App::shareWait() const {
    if (!shareRequest_ && !share_) return -1;
    if (share_) return shareServer_->waiting() ? share_->timeout() : 0;
    return std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(shareAt_ - std::chrono::steady_clock::now()).count()));
}

void App::tickShare() {
    const auto now = std::chrono::steady_clock::now();
    if (!shareRequest_ && !share_) return;
    // Nobody waits for the answer any more: the app has stopped asking. Or the screen got locked.
    if (!shareServer_->waiting() || lock_) {
        endShare();
        return;
    }
    if (shareWaiting_ && now >= shareAt_) {
        shareWaiting_ = false;
        if (screencopy_ && shm_)
            for (const auto& output : outputs_)
                shareFrames_.emplace_back(output->name, std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, output->handle));
        shareAt_ = now + std::chrono::milliseconds(700);
    }
    if (shareRequest_ && !shareWaiting_ &&
        (now >= shareAt_ || std::ranges::all_of(shareFrames_, [](const auto& frame) { return frame.second->finished(); }))) {
        std::map<std::string, std::shared_ptr<const Image>> screens;
        for (const auto& [name, frame] : shareFrames_) {
            if (!frame->finished() || !frame->frame().data) continue;
            const OutputCapture::Frame& f = frame->frame();
            screens[name] = capture::toImage(f.data, f.width, f.height, f.stride, f.format, f.flipped, 1000, newImageId(), 1);
        }
        shareFrames_.clear();
        const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
        Output* chosen = nullptr;
        for (auto& output : outputs_)
            if (!chosen || output->name == focused) chosen = output.get();
        share::Request request = std::move(*shareRequest_);
        shareRequest_.reset();
        if (!chosen) {
            endShare();
            return;
        }
        share_ = std::make_unique<SharePicker>(*this, chosen->handle, chosen->name, std::move(request), std::move(screens));
    }
    if (!share_) return;
    share_->tick();
    if (share_->takeWantsArea()) {
        share_->hide(true);
        for (const auto& output : outputs_) shareAreas_.push_back(std::make_unique<ShareArea>(*this, output->handle, output->name));
    }
    bool back = false;
    if (std::ranges::any_of(shareAreas_, [](const auto& area) { return area->drawing(); }))
        for (const auto& area : shareAreas_)
            if (!area->drawing()) area->clear();
    for (const auto& area : shareAreas_) {
        if (const auto drawn = area->takeResult()) {
            share_->area(area->outputName(), drawn->x, drawn->y, drawn->width, drawn->height);
            shareAreas_.clear();
            break;
        }
        back |= area->takeCancelled();
    }
    if (back) {
        shareAreas_.clear();
        share_->hide(false);
    }
    if (const auto answer = share_->takeAnswer()) shareAnswer_ = *answer;
    // The app hears it when the dialog is gone, so that it is not in the first picture shared.
    if (share_->finished()) {
        shareServer_->answer(shareAnswer_);
        shareAnswer_.clear();
        share_.reset();
        redrawAll();
    }
}

// ---- The dock, the desktop and their menu ---------------------------------------------

bool App::captureWindows() {
    if (!windowCapture_ && windowExports_ && shm_) {
        windowCapture_ = std::make_unique<WindowCapture>(shm_, shmFormats_, windowExports_);
        windowCapture_->useDmaBuf(dmabuf_.get());
    }
    return windowCapture_ != nullptr;
}

void App::dockChanged() {
    for (auto& output : outputs_)
        if (output->dock) output->dock->changed();
}

int App::monitorWidth(const std::string& monitor) const {
    for (const auto& output : outputs_)
        if (output->name == monitor && output->catcher) return output->catcher->width();  // it covers all of it
    return 0;
}

Desk* App::deskOn(const std::string& monitor) const {
    if (monitor.empty()) return nullptr;
    for (const auto& output : outputs_)
        if (output->name == monitor) return output->desk.get();
    return nullptr;
}

// Laid out and drawn at the end of the round: this is asked for from within drawing too.
void App::deskChanged() { deskDirty_ = true; }

void App::deskPressed() {
    dismissBars();
    if (panel_) panel_->close();
}

float App::workTop() const {
    if (!atBottom_) return static_cast<float>(theme::barHeight + theme::barMargin);
    return Settings::get().dock() == static_cast<int>(DockMode::Always) ? static_cast<float>(Dock::depth) : 0.0f;
}

void App::arrangeDesk() {
    if (!deskFolder_) return;
    std::vector<DeskFolder::Grid> grids;
    for (const auto& output : outputs_) {
        if (!output->desk) continue;
        const auto grid = output->desk->grid();
        if (!grid) return;  // it will say soon; until then nothing jumps about
        grids.push_back(*grid);
    }
    deskFolder_->arrange(grids);
}

void App::say(const std::string& glyph, const std::string& title, const std::string& text) {
    OsdEvent event;
    event.glyph = glyph;
    event.title = title;
    event.subtitle = text;
    showOsd(event);
}

void App::openMenu(const std::string& monitor, float x, float y, bool fromBottom, std::vector<MenuEntry> entries) {
    if (lock_ || entries.empty()) return;
    for (const auto& output : outputs_) {
        if (output->name != monitor) continue;
        // Asked for from within that surface's own events: made once those are over.
        defer([this, monitor, x, y, fromBottom, entries = std::move(entries)] {
            for (const auto& found : outputs_)
                if (found->name == monitor) menu_ = std::make_unique<ContextMenu>(*this, found->handle, monitor, x, y, fromBottom, entries);
        });
        return;
    }
}

int App::desktopWait() const {
    if (deskDirty_) return 0;
    int wait = dockModel_ ? dockModel_->timeout() : -1;
    for (const auto& output : outputs_) {
        const int soon = output->dock ? output->dock->timeout() : -1;
        if (soon >= 0) wait = wait < 0 ? soon : std::min(wait, soon);
    }
    return wait;
}

// Docks and desktops come and go with the settings and the monitors.
void App::tickDesktop() {
    const auto mode = static_cast<DockMode>(Settings::get().dock());
    const bool icons = Settings::get().desktopIcons();
    const bool windowsChanged = wm_ && wm_->takeWindowsChanged();
    if (const int size = Settings::get().desktopIconSize(); std::exchange(deskIconSize_, size) != size) {
        // Made again, large enough.
        bigIcons_.reset();
        bigAppIcons_.reset();
        if (deskFolder_) deskFolder_->forgetIcons();
        deskChanged();
    }
    if (mode != DockMode::Off && !dockModel_) {
        dockModel_ = std::make_unique<DockModel>(*this);
        dockModel_->refresh();
    }
    if (icons && !deskFolder_) deskFolder_ = std::make_unique<DeskFolder>();
    bool other = false;
    for (auto& output : outputs_) {
        // A monitor says its name after it is there; places on the desktop go by it.
        if (output->name == "output" && wl_output_get_version(output->handle) >= WL_OUTPUT_NAME_SINCE_VERSION) continue;
        if (output->dock && (output->dock->gone() || output->dock->mode() != mode)) {
            output->dock.reset();
            if (dockModel_) dockModel_->changed();
        }
        if (mode != DockMode::Off && !output->dock)
            output->dock = std::make_unique<Dock>(*this, output->handle, output->name, mode);
        if (output->desk && (!icons || output->desk->gone())) {
            output->desk.reset();
            other = true;
        }
        if (icons && !output->desk) {
            output->desk = std::make_unique<Desk>(*this, output->handle, output->name);
            other = true;
        }
        const float room = mode == DockMode::WhenEmpty ? static_cast<float>(Dock::depth) : 0.0f;
        if (output->desk) output->desk->setInset(atBottom_ ? room : 0, atBottom_ ? 0 : room);
    }
    if (other) deskChanged();
    if (mode == DockMode::Off) dockModel_.reset();
    if (!icons && deskFolder_) {
        deskFolder_.reset();
        deskState_ = {};
    }
    if (dockModel_) {
        if (windowsChanged) dockModel_->changed();
        if (dockModel_->tick()) dockChanged();
        for (auto& output : outputs_)
            if (output->dock) output->dock->tick();
    }
    if (menu_ && menu_->finished()) menu_.reset();
    // Only once it is gone the pointer comes back to the dock below.
    if (!menu_ && deferred_.empty())
        for (auto& output : outputs_)
            if (output->dock) output->dock->menuClosed();
    if (deskFolder_ && !deskState_.renameSoon.empty()) {
        const DeskFile* file = deskFolder_->find(deskState_.renameSoon);
        Desk* desk = file ? deskOn(file->monitor) : nullptr;
        if (desk) desk->startRename(std::exchange(deskState_.renameSoon, {}));
    }
    if (const DeskFile* file = deskFolder_ ? deskFolder_->find(deskState_.renaming) : nullptr; !file || lock_) {
        // Done, or the file went away while its name was typed.
        deskState_.renaming.clear();
        typing_.reset();
    } else if (!typing_) {
        for (const auto& output : outputs_)
            if (output->name == file->monitor) typing_ = std::make_unique<KeyHold>(*this, output->handle, output->name);
    }
    if (std::exchange(deskDirty_, false)) {
        arrangeDesk();
        for (auto& output : outputs_)
            if (output->desk) output->desk->requestRedraw();
    }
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

void App::syncTheme(bool instant) {
    const Settings& settings = Settings::get();
    if (themeDirty_ || settings.revision() != themeRevision_) {
        themeDirty_ = false;
        themeRevision_ = settings.revision();
        const bool fromWallpaper = settings.themeFromWallpaper() && haveThemeSeed_;
        const float scale = static_cast<float>(settings.themeColourfulness());
        ThemeKey key;
        if (fromWallpaper) key = {1, themeSeed_.hue, themeSeed_.chroma, scale, themeSeed_.chromatic};
        else key.mode = 0;
        if (!(key == themeKey_)) {
            themeKey_ = key;
            fadeTo_ = fromWallpaper ? palette::schemeFor(themeSeed_, scale) : theme::tokyoNight();
            if (instant || !ready_) {
                theme::apply(fadeTo_);
                fading_ = false;
            } else {
                fadeFrom_ = theme::current();
                fadeStart_ = std::chrono::steady_clock::now();
                fading_ = true;
            }
        }
    }
    if (!fading_) return;
    constexpr float fadeSeconds = 0.45f;
    const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - fadeStart_).count() / fadeSeconds;
    if (t >= 1.0f) {
        theme::apply(fadeTo_);  // exactly, so that Tokyo Night comes back to the last bit
        fading_ = false;
    } else {
        const float eased = t * t * (3.0f - 2.0f * t);
        theme::apply(palette::blend(fadeFrom_, fadeTo_, eased));
    }
    redrawEverything();
}

namespace {
// The time here as the calendar counts it.
ical::Civil civilOf(std::time_t at) {
    std::tm local{};
    localtime_r(&at, &local);
    return ical::civil(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec);
}
std::string clockText(std::time_t at) {
    std::tm local{};
    localtime_r(&at, &local);
    return std::format("{:02}:{:02}", local.tm_hour, local.tm_min);
}
}  // namespace

AgendaView App::agendaView(std::int64_t day) const {
    AgendaView view;
    const std::chrono::sys_days date{std::chrono::days{day}};
    const std::int64_t today = std::chrono::sys_days{Clock::today()}.time_since_epoch().count();
    if (day == today) view.title = "Today";
    else if (day == today + 1) view.title = "Tomorrow";
    else if (day == today - 1) view.title = "Yesterday";
    else {
        const std::time_t noon = ical::hereAt(day * 86400 + 43200);
        std::tm local{};
        localtime_r(&noon, &local);
        char text[48];
        std::strftime(text, sizeof text, "%a %-d %B", &local);
        view.title = text;
    }
    if (!agenda_) return view;
    const std::time_t from = ical::hereAt(day * 86400), to = ical::hereAt((day + 1) * 86400);
    for (const Agenda::Entry& entry : agenda_->onDay(date)) {
        AgendaView::Row row;
        row.title = entry.title;
        row.uid = entry.uid;
        row.source = entry.source;
        row.own = entry.own && !entry.uid.empty();
        // One that goes on from the day before, or into the next, says only what happens on this one.
        if (entry.allDay || (entry.start < from && entry.end >= to)) row.about = "All day";
        else if (entry.start < from) row.about = "Until " + clockText(entry.end);
        else if (entry.end > to) row.about = "From " + clockText(entry.start);
        else row.about = clockText(entry.start) + (entry.end > entry.start ? " \u2013 " + clockText(entry.end) : "");
        if (!entry.place.empty()) row.about += "  \u00b7  " + entry.place;
        else if (!entry.own) row.about += "  \u00b7  " + entry.calendar;
        view.rows.push_back(std::move(row));
    }
    return view;
}

// Reminders of what is about to start.
void App::checkAgenda() {
    if (!agenda_) return;
    for (const Agenda::Reminder& reminder : agenda_->takeReminders(Settings::get().eventReminder())) {
        const Agenda::Entry& entry = reminder.entry;
        const std::int64_t minutes = (reminder.left + 30) / 60;
        std::string when;
        if (entry.allDay) {
            when = spokenTime(civilOf(entry.start), civilOf(entry.end), true, civilOf(std::time(nullptr)));
        } else {
            when = minutes < 1 ? "Now" : minutes == 1 ? "In a minute" : minutes < 60 ? std::format("In {} minutes", minutes)
                   : minutes < 24 * 60 ? std::format("In {} h", minutes / 60) + (minutes % 60 ? std::format(" {} min", minutes % 60) : "") : "";
            const std::string at = minutes < 24 * 60 ? clockText(entry.start) + (entry.end > entry.start && entry.end - entry.start < 86400 ? " \u2013 " + clockText(entry.end) : "")
                                                     : spokenTime(civilOf(entry.start), civilOf(entry.end), false, civilOf(std::time(nullptr)));
            when += (when.empty() ? "" : "  \u00b7  ") + at;
        }
        if (!entry.place.empty()) when += "  \u00b7  " + entry.place;
        if (!notifications_) {
            showOsd({OsdEvent::Kind::Card, "\U000F00F0", entry.title, when, 0, false, false});
            continue;
        }
        Notification note;
        note.app = "Calendar";
        note.summary = entry.title;
        note.body = when;
        note.icon = notifications_->iconNamed("x-office-calendar");
        if (!note.icon) note.icon = notifications_->iconNamed("office-calendar");
        notifications_->post(std::move(note), 15000);
    }
}

WeatherView App::weatherView() const {
    WeatherView view;
    const Settings& settings = Settings::get();
    if (!weather_ || !settings.weather()) return view;
    const Weather::Report* report = weather_->report();
    if (!report) return view;
    const bool fahrenheit = settings.fahrenheit();
    const auto degrees = [&](double celsius) {
        const long n = std::lround(fahrenheit ? celsius * 9 / 5 + 32 : celsius);
        return (n < 0 ? "\u2212" + std::to_string(-n) : std::to_string(n)) + "\u00b0";
    };
    view.shown = true;
    view.glyph = Weather::glyph(report->code, report->day);
    view.temperature = degrees(report->temperature);
    view.words = Weather::words(report->code);
    if (!report->days.empty())
        view.range = "H " + degrees(report->days.front().high) + " \u00b7 L " + degrees(report->days.front().low);
    view.feels = "Feels like " + degrees(report->feels);
    view.feelsShort = degrees(report->feels);
    view.place = weather_->placeName(settings.nightLatitude(), settings.nightLongitude());
    // The forecast: today and the days after, each with its hours every three hours.
    const auto shown = [&](double celsius) { return static_cast<float>(fahrenheit ? celsius * 9 / 5 + 32 : celsius); };
    const std::time_t now = std::time(nullptr);
    bool first = true;
    for (std::size_t i = 0; i < report->days.size() && view.days.size() < 6; ++i) {
        const Weather::Day& day = report->days[i];
        const std::time_t end = day.date + 26 * 3600;  // safe across a clock change
        if (day.date + 24 * 3600 <= now) continue;     // yesterday, in a report from before midnight
        WeatherView::Day out;
        std::tm local{};
        localtime_r(&day.date, &local);
        char name[16], date[24];
        std::strftime(name, sizeof name, "%a", &local);
        std::strftime(date, sizeof date, "%A %-d %B", &local);
        out.name = first ? "Today" : name;
        out.date = first ? std::string("Today, ") + (date + std::string(date).find(' ') + 1) : date;
        first = false;
        out.glyph = Weather::glyph(day.code, true);
        out.words = Weather::words(day.code);
        out.high = degrees(day.high);
        out.low = degrees(day.low);
        out.rain = day.rain >= 20 ? std::to_string(day.rain) + "%" : "";
        out.highValue = shown(day.high);
        out.lowValue = shown(day.low);
        int firstHour = -1;
        for (const Weather::Hour& hour : report->hours) {
            if (hour.time < day.date || hour.time >= end || out.hours.size() >= 8) continue;
            std::tm at{};
            localtime_r(&hour.time, &at);
            if (at.tm_mday != local.tm_mday || hour.time + 3600 <= now) continue;  // another day, or gone
            if (firstHour < 0) firstHour = at.tm_hour;
            if ((at.tm_hour - firstHour) % 3 != 0) continue;  // every third hour from the first one shown
            char time[8];
            std::strftime(time, sizeof time, "%H:%M", &at);
            out.hours.push_back({time, Weather::glyph(hour.code, hour.day), degrees(hour.temperature),
                                 hour.rain >= 20 ? std::to_string(hour.rain) + "%" : ""});
        }
        view.days.push_back(std::move(out));
    }
    if (!view.days.empty()) {
        view.coldest = view.days.front().lowValue;
        view.warmest = view.days.front().highValue;
        for (const WeatherView::Day& day : view.days) {
            view.coldest = std::min(view.coldest, day.lowValue);
            view.warmest = std::max(view.warmest, day.highValue);
        }
    }
    return view;
}

void App::redrawAll() {
    for (auto& output : outputs_) {
        if (output->bar) output->bar->requestRedraw();
    }
    if (panel_) panel_->requestRedraw();
    if (song_) song_->invalidate();
    if (lock_) lock_->redraw();
}

void App::showSong() {
    static const bool off = std::getenv("NEWSHELL_NO_SONG_CARD") != nullptr;
    if (!Settings::get().songCard() || off) return;
    // Not over the control centre or a popup, which already show the song.
    if (panel_ || switcher_ || launcher_ || overview_ || capture_ || scroll_ || backdropCapture_ || lock_) return;
    for (const auto& output : outputs_) {
        if (output->bar && output->bar->popupOpen()) return;
    }
    if (song_ && !song_->finished()) {
        song_->restart();
        return;
    }
    const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (!chosen || output->name == focused) chosen = output.get();
    }
    if (chosen) song_ = std::make_unique<SongCard>(*this, chosen->handle, chosen->name);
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
