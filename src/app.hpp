#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "art.hpp"
#include "audio.hpp"
#include "bar.hpp"
#include "catcher.hpp"
#include "cava.hpp"
#include "clock.hpp"
#include "egl.hpp"
#include "gamehold.hpp"
#include "displays.hpp"
#include "desk.hpp"
#include "deskfiles.hpp"
#include "dock.hpp"
#include "menu.hpp"
#include "scroll.hpp"
#include "settings_window.hpp"
#include "share.hpp"
#include "greeter.hpp"
#include "config.hpp"
#include "hyprland.hpp"
#include "icons.hpp"
#include "input.hpp"
#include "launcher.hpp"
#include "loop.hpp"
#include "bluetooth.hpp"
#include "keys.hpp"
#include "agenda.hpp"
#include "backdrop.hpp"
#include "capture.hpp"
#include "lock.hpp"
#include "logind.hpp"
#include "clipboard.hpp"
#include "words.hpp"
#include "files.hpp"
#include "camera.hpp"
#include "phone.hpp"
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
#include "polkit.hpp"
#include "ddc.hpp"
#include "drives.hpp"
#include "links.hpp"
#include "picker.hpp"
#include "prompt.hpp"
#include "idle.hpp"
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
    class App* app = nullptr;
    wl_output* handle = nullptr;
    std::uint32_t globalName = 0;  // registry id, used when it is unplugged
    std::string name = "output";   // e.g. "DP-1"
    std::unique_ptr<Bar> bar;
    std::unique_ptr<Dock> dock;
    std::unique_ptr<Desk> desk;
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
    // The login screen instead of the shell (see greeter.hpp); greet() runs it.
    struct AsGreeter {
        bool preview = false;
    };
    explicit App(AsGreeter how);
    void greet();
    // The colours and wallpapers as they are now.
    greeter::Look lookNow() const;
    ~App();
    App(const App&) = delete;
    App& operator=(const App&) = delete;

    void run();

    wl_compositor* compositor() const { return compositor_; }
    zwlr_layer_shell_v1* layerShell() const { return layerShell_; }
    wp_viewporter* viewporter() const { return viewporter_; }
    xdg_wm_base* windowShell() const { return windowShell_; }
    // The settings window: opens it, or closes it when it has the keyboard already.
    void openSettings(bool toggle = false);
    Displays* displays() const { return displays_ && displays_->available() ? displays_.get() : nullptr; }  // nullptr when the compositor has no such thing
    // A setting was changed in the window: what depends on it follows.
    void settingChanged(const std::string& key);
    // Lets go of the monitors: the compositor's config sets them up again.
    void forgetDisplays();
    void monitorsChanged() {
        if (displays_) displays_->lookSoon();
    }
    // The keyboard went to a surface of the shell, or away (nullptr).
    void keyboardMoved(const wl_surface* surface);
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
    // Larger ones, for the dock and the desktop: by theme name, and by an app's window class.
    std::shared_ptr<const Image> bigIcon(const std::string& name) {
        if (!bigIcons_) bigIcons_ = std::make_unique<Icons>(std::string(config::iconTheme), Settings::get().desktopIconSize() > 64 ? 256 : 128);
        return name.empty() ? nullptr : bigIcons_->named(name);
    }
    std::shared_ptr<const Image> bigAppIcon(const std::string& appId, int pid = 0) {
        if (appId == SettingsWindow::appId) return bigIcon("preferences-system");
        if (!bigAppIcons_) bigAppIcons_ = std::make_unique<AppIcons>(std::string(config::iconTheme), Settings::get().desktopIconSize() > 64 ? 256 : 128);
        return bigAppIcons_->forApp(appId, pid);
    }
    // An application's icon, large. A Steam game gets its own even when its entry has only Steam's; `settled` is false
    // while that is still being fetched, and this one stands in for it.
    std::shared_ptr<const Image> entryIcon(const DesktopApp& entry, bool& settled);
    std::shared_ptr<const Image> steamIcon(const std::string& game, bool& settled);
    // The launcher is there, open or on its way out.
    bool launcherAround() const { return launcher_ != nullptr; }
    void closeLauncher();
    // Shows a folder in the file manager.
    static void openFolder(const std::string& path);
    // What the docks show. There while a dock is.
    DockModel& dock() { return *dockModel_; }
    bool hasDock() const { return dockModel_ != nullptr; }
    void dockChanged();
    int monitorWidth(const std::string& monitor) const;  // in logical pixels; 0 before it is known
    // Pictures of windows can be taken (this gets ready for it).
    bool captureWindows();
    bool overviewOpen() const { return overview_ != nullptr; }
    // The desktop: its files, what is chosen there, and the part of it on a monitor (nullptr without one).
    bool hasDesk() const { return deskFolder_ != nullptr; }
    DeskFolder& deskFolder() { return *deskFolder_; }
    DeskState& desk() { return deskState_; }
    Desk* deskOn(const std::string& monitor) const;
    void deskChanged();
    void deskPressed();  // a click there closes the bar's popups
    float workTop() const;  // where the desktop begins, below the bar
    // A menu on a monitor; see ContextMenu.
    void openMenu(const std::string& monitor, float x, float y, bool fromBottom, std::vector<MenuEntry> entries);
    // A card in the on-screen display.
    void say(const std::string& glyph, const std::string& title, const std::string& text);
    Wallpapers& wallpapers() { return *wallpapers_; }
    // The lock screen: locks the session (does nothing when it is locked already).
    void lock();
    // Locks once the event being handled is done (a click on the panel's lock button).
    void lockSoon() { lockPending_ = true; }
    // The compositor says the screen is locked now.
    void lockReached();
    bool isLocked() const { return lock_ != nullptr; }
    ext_session_lock_manager_v1* sessionLockManager() const { return sessionLocks_; }
    zwlr_output_power_manager_v1* outputPower() const { return outputPower_; }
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
    bool gameModeByFullscreen() const { return gameOn_ && !gameManual_ && !gameHold_.active(); }
    // The tile and the command: on if off; off if on, even for the fullscreen window that started it.
    void toggleGameMode(bool announce = true);
    // Caffeine: the screen does not dim, lock or sleep on its own (it needs logind).
    bool caffeine() const { return logind_ && logind_->awake(); }
    bool caffeineAvailable() const { return logind_ != nullptr; }
    void toggleCaffeine(bool announce = true);
    bool idleBlocked() const { return logind_ && logind_->idleBlocked(); }
    void suspend() {
        if (logind_) logind_->suspend();
    }
    // Do Not Disturb lives in the notification service when there is one.
    bool dnd() const { return notifications_ ? notifications_->dnd() : dnd_; }
    void setDnd(bool on) {
        dnd_ = on;
        if (notifications_) notifications_->setDnd(on);
        redrawAll();
    }
    Links* links() const { return links_.get(); }     // nullptr without a system bus
    Drives* drives() const { return drives_.get(); }  // likewise
    // The brightness of the monitor by that name (or of all, by the setting); none when it cannot be set.
    std::optional<float> brightness(const std::string& output) const;
    void setBrightness(const std::string& output, float level);
    void lookAtBrightness();  // reads it again
    void openPicker();
    void closePicker() { pickerDone_ = true; }  // at the end of the round: a picker may be asking
    void pickedColour(const Colour& colour);
    Polkit* polkit() const { return polkit_.get(); }  // nullptr when prompts are not ours
    Notifications* notifications() const { return notifications_.get(); }  // nullptr if unavailable
    Weather* weather() const { return weather_.get(); }
    WeatherView weatherView() const;
    Agenda* agenda() const { return agenda_.get(); }
    // A day's events, for the calendar popup.
    AgendaView agendaView(std::int64_t day) const;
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
        if (appId == SettingsWindow::appId) return icons().named("preferences-system");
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
    Files& files() { return *files_; }
    Phone* phone() const { return phone_.get(); }  // nullptr when it is switched off
    // Who listens to a microphone, and who has a camera open.
    const BarState::InUse& microphone() const { return microphone_; }
    const BarState::InUse& camera() const { return camera_; }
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
        if (!renderer_) {
            renderer_ = std::make_unique<Renderer>();
            egl_->onSwap([this] { if (renderer_) renderer_->flush(); });
        }
        return *renderer_;
    }
    bool atBottom() const { return atBottom_; }
    // Reads what a backup was restored over: settings, muted apps, wallpapers, launcher favourites.
    void reloadState();

private:
    void cleanup();
    // One round of the event loop: sleep until something happens, then handle it.
    void round();
    void end(int signalNumber);
    void readSignals();
    void tickTrim();
    // Each part of the shell signs up for what it waits for; they are in src/app/, one file each.
    Loop loop_;
    void watchSecurity();
    void watchDevices();
    void watchDay();
    void watchModes();
    void watchLook();
    void watchMusic();
    void watchPopups();
    void watchDesktop();
    void watchCapture();
    void watchRest();
    void watchGreeter();
    // The bars, the control centre and the rest once the parts have had their turns, however many of them ask for it.
    void redrawSoon() { redraw_ = true; }
    void redrawIfAsked();
    bool redraw_ = false;
    // The monitor with the focus, or else the first; nullptr without any.
    Output* focusedOutput() const;
    Output* outputOrFirst(const std::string& name) const;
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
    void tickSettings();
    void tickPopups();
    void tickDesktop();
    int desktopWait() const;
    void arrangeDesk();
    bool deskDirty_ = false;
    int deskIconSize_ = 0;  // the size the icons there were made for
    // Starts the overview once its backdrop is ready (or has taken too long).
    void finishOverview();
    void finishCaptureFreeze();
    void tickCapture();
    void tickWindowPictures();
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
    GameHold gameHold_;            // running games that asked for it
    bool gameSuppressed_ = false;  // switched off by hand while a fullscreen window or such a game is up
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
    xdg_wm_base* windowShell_ = nullptr;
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
    zwlr_virtual_pointer_manager_v1* virtualPointers_ = nullptr;
    wl_data_device_manager* dataManager_ = nullptr;  // for pasting
    std::unique_ptr<Input> input_;  // the first seat's pointer

    Clock clock_;
    std::unique_ptr<WindowManager> wm_;
    std::unique_ptr<ArtLoader> art_;
    std::unique_ptr<Media> media_;  // uses art_, so declared after it
    Cava cava_;
    bool levelsCame_ = false;  // from it, in this round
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
    std::unique_ptr<Files> files_;
    std::unique_ptr<Cameras> cameras_;
    std::unique_ptr<Phone> phone_;
    void checkPhone();
    bool phoneTried_ = false;
    void checkInUse();
    std::vector<AudioListener> listenersSeen_;
    std::vector<Cameras::User> camerasSeen_;
    BarState::InUse microphone_, camera_;
    std::unique_ptr<Weather> weather_;
    std::unique_ptr<Agenda> agenda_;
    void checkAgenda();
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
    std::unique_ptr<Displays> displays_;
    unsigned displaysSeen_ = 0;
    std::optional<std::chrono::steady_clock::time_point> configAt_;  // to have the compositor's config read
    std::unique_ptr<SettingsWindow> settingsWindow_;
    bool settingsKeyboard_ = false;  // it has the keyboard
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
    // A screenshot of a whole page while it is being scrolled, and the writing of its file, which takes a while.
    std::unique_ptr<ScrollCapture> scroll_;
    std::future<shot::Saved> scrollSaved_;
    void startScroll(const CaptureOverlay::Request& request, const std::string& output, const std::shared_ptr<const Image>& frozen);
    void tickScroll();
    bool freezeRecord_ = false;  // the overlay opens in recording mode
    // The overview waits for a picture of the screen to blur: this is that request.
    std::unique_ptr<OutputCapture> backdropCapture_;
    std::string backdropOutput_;
    std::chrono::steady_clock::time_point backdropDeadline_{};
    std::unique_ptr<Backdrops> backdrops_;
    // Password prompts: shown while polkit has a question and the screen is not locked.
    void syncPrompt(bool changed);
    std::unique_ptr<Polkit> polkit_;
    std::unique_ptr<Links> links_;
    std::unique_ptr<Drives> drives_;
    void checkDrives();
    std::map<std::string, std::uint32_t> driveNotes_;  // drive -> its notification
    std::map<std::uint32_t, std::pair<std::string, std::string>> noteDrives_;  // and back: drive, volume
    std::unique_ptr<Ddc> ddc_;
    sys::Backlight backlight_;
    void flushBacklight();
    int brightnessWait() const;
    void stepBrightness(int direction);
    bool backlightPending_ = false;
    int backlightSent_ = -1;  // percent last given to the program
    std::chrono::steady_clock::time_point backlightWritten_{};
    std::vector<std::unique_ptr<Picker>> pickers_;
    std::vector<std::pair<std::string, std::unique_ptr<OutputCapture>>> pickFrames_;  // on their way
    bool pickWaiting_ = false, pickBlank_ = false, pickerDone_ = false;
    std::chrono::steady_clock::time_point pickAt_{};
    void tickPicker();
    bool picking() const { return pickWaiting_ || !pickFrames_.empty() || !pickers_.empty(); }
    std::unique_ptr<Prompt> prompt_;
    // What to share with an app: first the screens are copied, then the dialog opens over them.
    std::unique_ptr<share::Server> shareServer_;
    std::optional<share::Request> shareRequest_;
    std::vector<std::pair<std::string, std::unique_ptr<OutputCapture>>> shareFrames_;
    std::chrono::steady_clock::time_point shareAt_{};
    bool shareWaiting_ = false;  // for popups to be gone
    std::unique_ptr<SharePicker> share_;
    std::vector<std::unique_ptr<ShareArea>> shareAreas_;
    std::string shareAnswer_;
    void beginShare(share::Request request);
    void endShare();
    void tickShare();
    int shareWait() const;
    // Icons of Steam's games that could not be fetched.
    struct IconRetry {
        int tries = 0;
        std::chrono::steady_clock::time_point at{};  // of the next one; none while one is on its way
        bool told = false;
    };
    std::map<std::string, IconRetry> iconRetries_;
    int iconWait() const;
    void tickIcons();
    std::unique_ptr<Idle> idle_;
    ext_idle_notifier_v1* idleNotifier_ = nullptr;
    zwlr_output_power_manager_v1* outputPower_ = nullptr;
    std::unique_ptr<Logind> logind_;  // nullptr without a system bus
    std::unique_ptr<Greeter> greeter_;  // instead of all of the shell
    void connectDisplay();
    unsigned lookFor_ = 0;  // how the login screen was told to look
    std::string lookTheme_;
    std::thread look_;
    void shareLook();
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
    std::unique_ptr<Icons> bigIcons_;
    std::unique_ptr<AppIcons> bigAppIcons_;
    std::unique_ptr<DockModel> dockModel_;
    std::unique_ptr<DeskFolder> deskFolder_;
    DeskState deskState_;
    std::string deskKeyboard_;  // the monitor whose desktop has the keyboard
    std::unique_ptr<KeyHold> typing_;    // while a file on the desktop is renamed
    std::unique_ptr<ContextMenu> menu_;  // while one is open or leaving
    std::unique_ptr<AppIcons> appIcons_;  // made when the first window needs one
    std::optional<std::chrono::steady_clock::time_point> nextTick_;
    std::chrono::steady_clock::time_point lastSync_;
    std::unique_ptr<Egl> egl_;
    std::unique_ptr<Renderer> renderer_;
    std::vector<std::unique_ptr<Output>> outputs_;
};
