#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "art.hpp"
#include "audio.hpp"
#include "bar.hpp"
#include "catcher.hpp"
#include "cava.hpp"
#include "clock.hpp"
#include "egl.hpp"
#include "config.hpp"
#include "hyprland.hpp"
#include "icons.hpp"
#include "input.hpp"
#include "launcher.hpp"
#include "bluetooth.hpp"
#include "keys.hpp"
#include "backdrop.hpp"
#include "capture.hpp"
#include "lock.hpp"
#include "logind.hpp"
#include "clipboard.hpp"
#include "words.hpp"
#include "weather.hpp"
#include "lyrics.hpp"
#include "wifi.hpp"
#include "media.hpp"
#include "panel.hpp"
#include "switcher.hpp"
#include "wallpapers.hpp"
#include "system.hpp"
#include "target.hpp"
#include "protocols.hpp"
#include "renderer.hpp"
#include "notifications.hpp"
#include "palette.hpp"
#include "power.hpp"
#include "sysmon.hpp"
#include "songcard.hpp"
#include "osd.hpp"
#include "overview.hpp"
#include "capture_overlay.hpp"
#include "recorder.hpp"
#include "toast.hpp"
#include "sun.hpp"
#include "watch.hpp"
#include "tray.hpp"

// One connected monitor.
struct Output {
    wl_output* handle = nullptr;
    std::uint32_t globalName = 0;  // registry id, used when it is unplugged
    std::string name = "output";   // e.g. "DP-1"
    std::unique_ptr<Bar> bar;
    std::unique_ptr<Catcher> catcher;  // takes a click anywhere while a bar popup is open

    Output() = default;
    Output(const Output&) = delete;
    Output& operator=(const Output&) = delete;
    ~Output();
};

// Owns the Wayland connection and keeps one bar per monitor.
class App {
public:
    explicit App(bool atBottom);
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    void run();

    wl_compositor* compositor() const { return compositor_; }
    zwlr_layer_shell_v1* layerShell() const { return layerShell_; }
    wp_viewporter* viewporter() const { return viewporter_; }
    wp_fractional_scale_manager_v1* fractionalScaleManager() const { return fractionalManager_; }
    const Egl& egl() const { return *egl_; }
    wp_cursor_shape_manager_v1* cursorShapeManager() const { return cursorShapes_; }
    Input* input() const { return input_.get(); }  // nullptr without a seat
    // nullptr outside Hyprland.
    hyprland_focus_grab_manager_v1* focusGrabManager() const { return focusGrabs_; }
    // Closes the popups of every bar, and the control centre.
    void dismissPopups();
    // A key meant for a text field.
    void typed(const KeyPress& press);
    wl_display* display() const { return display_; }
    // The hub button's click: opens the control centre on that monitor, or closes it.
    void togglePanel(Output& output);
    void closePanel();
    // Opens the wallpaper switcher on a monitor (the focused one when the name is empty), or
    // closes it when it is open there.
    void openSwitcher(const std::string& monitor);
    // Opens the overview on the monitor with the focus, or closes it. With `cycle` a second
    // press goes on to the next window instead (for Alt+Tab).
    void openOverview(bool cycle);
    // Opens the capture overlay (screenshots) on the monitor with the focus. Pressed again it
    // closes, and it also cancels a screenshot that is waiting out its delay.
    void openCapture(bool record = false);
    // Screen recording: the timer in the bar, and stopping it.
    std::optional<int> recordingSeconds() const;
    bool recording() const { return recorder_ && recorder_->active(); }
    void stopRecording();
    void toggleRecording();
    // Pictures of windows; nullptr when the compositor cannot export them.
    WindowCapture* windowCapture() const { return windowCapture_.get(); }
    // Opens the launcher on a monitor (the focused one when the name is empty), starting with a
    // search; when it is open already it closes, or shows that search when it showed another.
    void openLauncher(const std::string& monitor, const std::string& query = "");
    // Does something once the current round of events is over: for a popup that must be gone first.
    void defer(std::function<void()> job) { deferred_.push_back(std::move(job)); }
    WindowManager* wm() const { return wm_.get(); }  // nullptr outside Hyprland and niri
    // Icons by theme name, for the launcher.
    Icons& icons() {
        if (!icons_) icons_ = std::make_unique<Icons>(std::string(config::iconTheme));
        return *icons_;
    }
    Wallpapers& wallpapers() { return *wallpapers_; }
    // The lock screen: locks the session (does nothing when it is locked already).
    void lock();
    // Locks once the event being handled is done (a click on the panel's lock button).
    void lockSoon() { lockPending_ = true; }
    // The compositor says the screen is locked now.
    void lockReached();
    bool isLocked() const { return lock_ != nullptr; }
    ext_session_lock_manager_v1* sessionLockManager() const { return sessionLocks_; }
    Backdrops& backdrops() { return *backdrops_; }
    // Every monitor's handle and name, for the lock screen.
    std::vector<std::pair<wl_output*, std::string>> outputHandles() const;
    void flushDisplay() { if (display_) wl_display_flush(display_); }
    // Caps Lock or another modifier changed.
    void modifiersChanged() { if (lock_) lock_->redraw(); }
    // The names of all monitors.
    std::vector<std::string> outputNames() const;
    // The song card leaves, as when a popup opens.
    void hideSong() { if (song_) song_->hide(); }
    bool panelOpenOn(const std::string& monitor) const {
        return panel_ && panel_->isOpen() && panel_->outputName() == monitor;
    }
    // The panel opened, closed or went away: the hub button follows.
    void panelChanged() { redrawAll(); }
    sys::NightMode& night() { return night_; }
    // The control centre tile and the launcher's action: a choice that holds until the next
    // sunrise or sunset when night mode follows the sun.
    void toggleNight();
    // Game mode: moving wallpapers freeze, the visualizer stops and animations are jumps. It follows a
    // fullscreen window (when the setting says so) or is switched on by hand.
    bool gameMode() const { return gameOn_; }
    bool gameModeByFullscreen() const { return gameOn_ && !gameManual_; }
    // The tile and the command: on if off; off if on, even for the fullscreen window that started it.
    void toggleGameMode(bool announce = true);
    // Caffeine: the screen does not dim, lock or sleep on its own (it needs logind).
    bool caffeine() const { return logind_ && logind_->awake(); }
    bool caffeineAvailable() const { return logind_ != nullptr; }
    void toggleCaffeine(bool announce = true);
    // Do Not Disturb lives in the notification service when there is one.
    bool dnd() const { return notifications_ ? notifications_->dnd() : dnd_; }
    void setDnd(bool on) {
        dnd_ = on;
        if (notifications_) notifications_->setDnd(on);
        redrawAll();
    }
    Notifications* notifications() const { return notifications_.get(); }  // nullptr if unavailable
    Weather* weather() const { return weather_.get(); }
    WeatherView weatherView() const;
    // Something about the notifications changed: toasts come and go, the panel
    // list and the hub button follow.
    void notificationsChanged();
    // Empty when no supported compositor is available.
    std::vector<WorkspaceItem> workspacesOn(const std::string& monitor) const {
        return wm_ ? wm_->workspacesOn(monitor) : std::vector<WorkspaceItem>{};
    }
    std::optional<WindowItem> activeWindowOn(const std::string& monitor) const {
        return wm_ ? wm_->activeWindowOn(monitor) : std::nullopt;
    }
    // The windows the compositor lists (empty without one).
    std::vector<WindowManager::Client> windowList() const {
        return wm_ ? wm_->clients() : std::vector<WindowManager::Client>{};
    }
    // The icon of an app by its window class, or nullptr.
    std::shared_ptr<const Image> appIcon(const std::string& appId, int pid = 0) {
        if (!appIcons_) appIcons_ = std::make_unique<AppIcons>(std::string(config::iconTheme));
        return appIcons_->forApp(appId, pid);
    }
    void focusWorkspace(const std::string& key) const {
        if (wm_) wm_->focusWorkspace(key);
    }
    Media* media() const { return media_.get(); }  // nullptr without a session bus
    Audio& audio() { return *audio_; }
    Power& power() { return *power_; }
    // The machine's battery and the batteries of what is connected: sysfs knows some, and Bluetooth
    // devices report theirs to BlueZ. One that both know is listed once, under BlueZ's name.
    PowerState powerView();
    SystemMonitor& sysmon() { return sysmon_; }
    Bluetooth* bluetooth() const { return bluetooth_.get(); }  // nullptr without a system bus
    Clipboard& clipboard() { return *clipboard_; }
    Words& words() { return *words_; }
    ArtLoader& art() { return *art_; }
    Lyrics* lyrics() const { return lyrics_.get(); }  // always there; idle without Kaiku
    Wifi* wifi() const { return wifi_.get(); }                 // likewise
    Tray* tray() const { return tray_.get(); }  // nullptr without a session bus
    // The visualizer's bar heights, empty without cava.
    std::optional<Cava::Levels> levels() const {
        if (!cava_.available() || gameOn_) return std::nullopt;
        return cava_.levels();
    }
    // The bar that owns this surface, or nullptr.
    Bar* barFor(const wl_surface* surface) const;
    // The bar or the panel that owns it, or nullptr.
    PointerTarget* targetFor(const wl_surface* surface) const;
    // Created on first use, so call it only with an EGL surface current.
    Renderer& renderer() {
        if (!renderer_) renderer_ = std::make_unique<Renderer>();
        return *renderer_;
    }
    bool atBottom() const { return atBottom_; }
    // Reads what a backup was restored over: settings, muted apps, wallpapers, launcher favourites.
    void reloadState();

private:
    void cleanup();
    // One round of the event loop: sleep until something happens, then handle it.
    void waitForEvents();
    void redrawAll();
    // Every open surface, for when the colours change.
    void redrawEverything();
    // The colour theme: Tokyo Night, or colours made from the wallpaper (see palette.hpp). Called every round of
    // the event loop; it only does something when the setting or the wallpaper's seed has changed, or a fade is on.
    void syncTheme(bool instant = false);
    palette::Seed themeSeed_;
    bool haveThemeSeed_ = false, themeDirty_ = false, fading_ = false;
    unsigned themeRevision_ = ~0u;
    struct ThemeKey {
        int mode = -1;
        float hue = 0, chroma = 0, scale = 0;
        bool chromatic = false;
        bool operator==(const ThemeKey&) const = default;
    } themeKey_;
    theme::Scheme fadeFrom_ = theme::tokyoNight(), fadeTo_ = theme::tokyoNight();
    std::chrono::steady_clock::time_point fadeStart_{};
    void showSong();
    // Starts the overview once its backdrop is ready (or has taken too long).
    void finishOverview();
    void finishCaptureFreeze();
    void tickCapture();
    int captureWait() const;
    void startRecording(const CaptureOverlay::Request& request, const std::string& output);
    void tickRecorder();
    void deliverShot(const Image& picture, const CaptureOverlay::Request& request);
    void tickOcr();
    void carryOutShot(const CaptureOverlay::Request& request, const std::shared_ptr<const Image>& frozen);
    void finishLiveShot(bool ok);
    void announceShot(const shot::Saved& saved);
    // Closes everything of the shell that sits over the desktop, before something else opens.
    void clearForFullScreen();
    // The on-screen display, on the monitor with the focus.
    void showOsd(const OsdEvent& event);
    void checkVolume();
    void checkBluetooth();
    void checkLocks();
    void checkUsb();
    // Night mode by the sun: turns it on and off, and starts it again when it ends by itself.
    void updateNight();
    void nightEnded();
    int nightWait() const;
    sun::Clock::time_point nightNow() const;
    void dismissBars();
    // True while some bar shows a progress bar that is moving.
    bool progressMoving() const;
    void updateGameMode();
    bool gameManual_ = false;      // switched on by hand
    bool gameSuppressed_ = false;  // switched off by hand while a fullscreen window is up
    bool gameOn_ = false;
    bool heldShown_ = false;  // ending game mode showed the held notifications' card
    bool popupsWere_ = false;  // a popup was open at the last look
    std::optional<std::chrono::steady_clock::time_point> trimAt_;  // when to give freed memory back
    // Redraws those bars and now and then checks the position with the player.
    void tickProgress();
    std::chrono::milliseconds currentTick() const;

    static void onGlobal(void* data, wl_registry* registry, std::uint32_t name,
                         const char* interface, std::uint32_t version);
    static void onGlobalRemove(void* data, wl_registry* registry, std::uint32_t name);

    bool atBottom_;
    bool lockPending_ = false;
    bool ready_ = false;  // true once the initial globals are bound

    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    wl_compositor* compositor_ = nullptr;
    zwlr_layer_shell_v1* layerShell_ = nullptr;
    wp_viewporter* viewporter_ = nullptr;
    wp_fractional_scale_manager_v1* fractionalManager_ = nullptr;
    wp_cursor_shape_manager_v1* cursorShapes_ = nullptr;
    hyprland_focus_grab_manager_v1* focusGrabs_ = nullptr;
    ext_session_lock_manager_v1* sessionLocks_ = nullptr;
    wl_shm* shm_ = nullptr;
    ShmFormats shmFormats_;
    zwp_linux_dmabuf_v1* dmabufManager_ = nullptr;  // handed to dmabuf_, which destroys it
    std::uint32_t dmabufVersion_ = 0;
    hyprland_toplevel_export_manager_v1* windowExports_ = nullptr;
    zwlr_screencopy_manager_v1* screencopy_ = nullptr;
    wl_data_device_manager* dataManager_ = nullptr;  // for pasting
    std::unique_ptr<Input> input_;  // the first seat's pointer

    Clock clock_;
    std::unique_ptr<WindowManager> wm_;
    std::unique_ptr<ArtLoader> art_;
    std::unique_ptr<Media> media_;  // uses art_, so declared after it
    Cava cava_;
    std::unique_ptr<Audio> audio_;
    std::unique_ptr<Power> power_;
    SystemMonitor sysmon_;
    void checkSystem();
    int lowWarned_ = 100;  // the level a low-battery warning was last given at
    std::map<std::string, int> deviceWarned_;  // the same for each device, by key
    void checkDevices();
    void checkPower();
    void checkWallpaperPlayers();
    std::unique_ptr<Tray> tray_;
    std::unique_ptr<Bluetooth> bluetooth_;
    std::unique_ptr<Wifi> wifi_;
    std::unique_ptr<Lyrics> lyrics_;
    std::unique_ptr<Clipboard> clipboard_;
    std::unique_ptr<Words> words_;
    std::unique_ptr<Weather> weather_;
    bool kaikuShown_ = false;  // the player on screen is Kaiku
    std::unique_ptr<Notifications> notifications_;
    std::unique_ptr<SongCard> song_;  // while a new song's card shows or is leaving
    std::unique_ptr<Toasts> toasts_;  // while any toast shows or is leaving
    std::unique_ptr<Osd> osd_;        // while the on-screen display shows or is leaving
    LockLeds leds_;
    UsbWatch usb_;
    // What the on-screen display compares with to see what changed.
    struct VolumeSeen {
        bool known = false;
        std::string device;
        int percent = 0;
        bool muted = false;
    } volumeSeen_;
    struct DeviceSeen {
        std::string name, icon;
    };
    std::map<std::string, DeviceSeen> connected_;  // Bluetooth devices, by path
    bool bluetoothKnown_ = false;
    std::unique_ptr<Panel> panel_;  // while the control centre is open or sliding away
    std::unique_ptr<Wallpapers> wallpapers_;
    std::unique_ptr<Launcher> launcher_;  // while the launcher is open or leaving
    std::vector<std::function<void()>> deferred_;
    std::unique_ptr<Icons> icons_;  // made when the launcher first needs one
    std::unique_ptr<Switcher> switcher_;  // while the wallpaper switcher is open or leaving
    std::unique_ptr<DmaBufSupport> dmabuf_;         // GPU buffers; outlives every picture made of them
    std::unique_ptr<WindowCapture> windowCapture_;  // made with the first overview
    std::unique_ptr<Overview> overview_;            // while the overview is open or leaving
    // Screenshots: the screen is copied first (after a moment, when popups had to close), then the
    // overlay opens over that picture; with a delay a new picture is taken once it has passed.
    std::unique_ptr<CaptureOverlay> capture_;
    std::unique_ptr<OutputCapture> freeze_;
    std::string freezeOutput_;
    bool freezeWaiting_ = false;
    std::chrono::steady_clock::time_point freezeAt_{}, freezeDeadline_{};
    struct PendingShot {
        CaptureOverlay::Request request;
        std::string output;
        std::chrono::steady_clock::time_point at, liveAt, deadline;
        int shownSecond = -1;
        bool started = false;
    };
    std::optional<PendingShot> pendingShot_;
    std::unique_ptr<OutputCapture> liveShot_;
    std::unique_ptr<Recorder> recorder_;
    std::string ocrOut_;  // the files of the text reading in progress
    std::chrono::steady_clock::time_point ocrNext_{}, ocrDeadline_{};
    bool freezeRecord_ = false;  // the overlay opens in recording mode
    // The overview waits for a picture of the screen to blur: this is that request.
    std::unique_ptr<OutputCapture> backdropCapture_;
    std::string backdropOutput_;
    std::chrono::steady_clock::time_point backdropDeadline_{};
    std::unique_ptr<Backdrops> backdrops_;
    std::unique_ptr<Logind> logind_;  // nullptr without a system bus
    std::unique_ptr<Lock> lock_;      // while the screen is locked (or locking)
    int signalFd_ = -1;  // SIGUSR1 opens the switcher, SIGUSR2 locks: for key bindings
    sys::NightMode night_;
    struct NightPlan {
        bool automatic = false;
        double latitude = 0, longitude = 0;
        int kelvin = 0;
        bool operator==(const NightPlan&) const = default;
    };
    NightPlan nightPlan_;
    bool nightPlanKnown_ = false;
    bool nightWanted_ = false;                         // what the sun says now
    std::optional<sun::Clock::time_point> nightNext_;  // the next sunrise or sunset
    bool nightNextKnown_ = false;
    std::optional<bool> nightOverride_;  // the tile's choice, until nightNext_
    int nightFailures_ = 0;
    bool nightGaveUp_ = false;  // it keeps ending: left alone until the sun, the settings or the tile say so
    std::chrono::steady_clock::time_point nightStarted_{};
    std::chrono::steady_clock::time_point nightRetryAt_{};
    bool dnd_ = false;
    std::unique_ptr<AppIcons> appIcons_;  // made when the first window needs one
    std::optional<std::chrono::steady_clock::time_point> nextTick_;
    std::chrono::steady_clock::time_point lastSync_;
    std::unique_ptr<Egl> egl_;
    std::unique_ptr<Renderer> renderer_;
    std::vector<std::unique_ptr<Output>> outputs_;
};
