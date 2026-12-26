#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "spring.hpp"
#include "tray.hpp"
#include "workspaces.hpp"

enum class ControlKind {
    None,
    Workspace,
    Clock,     // opens and closes the calendar popup
    Calendar,  // the month grid: scrolling over it changes the month
    MonthPrevious,
    MonthNext,
    MonthToday,
    WeatherOpen,  // the weather chip in the calendar popup: the forecast instead of the month
    WeatherDay,   // a day in the forecast; the id is its number (0 is today)
    WeatherBack,  // from the hours back to the days, or from the days back to the month
    CalendarDay,  // a day in the month: its events; the id is the day's number since 1970
    AgendaBack,   // from them back to the month
    AgendaAdd,    // opens the launcher to write a new one
    AgendaRemove,  // takes an event out of the own calendar, at the second click; the id is its uid
    Panel,  // the popup's background: takes clicks but does nothing
    Cover,  // these two open and close the player popup
    Title,
    Player,  // chooses which player to show
    Seek,    // the progress bar
    LyricLine,  // a line in the player popup's lyrics; the id is its number
    LyricList,  // the lyrics' background: scrolling over it moves them
    LyricSync,  // the button that takes scrolled lyrics back to the line being sung
    Previous,
    Play,
    Next,
    Volume,  // opens and closes the audio popup
    Battery,       // opens and closes the battery popup
    PowerProfile,  // a profile in it; the id is its name
    Hub,
    TrayIcon,  // the id is the item's key
    // The menu popup of a tray item. An entry's id is its number in the menu.
    TrayEntry,
    TraySubmenu,
    TrayBack,  // from a submenu to the one before
    TrayList,  // the popup's rows: scrolling over them moves a long menu
    // The audio popup. Where there are several, the id says whose: "out", "in"
    // or an app stream's number.
    Level,       // a volume slider
    Mute,
    LevelArea,   // a card or row: scrolling over it changes that volume
    AppList,     // the card around the apps
    BluetoothPower,   // the switch in the Bluetooth card
    BluetoothDevice,  // a device; the id is its object path
    // The control centre panel. A tile's id is "wifi", "bluetooth", "dnd" or "night".
    HubLock,
    HubWallpaper,  // opens the wallpaper switcher
    // The wallpaper switcher. A card's id is its number in the list; a target's id is a
    // monitor's name, or "all".
    WallCard,
    WallSearch,
    WallTarget,
    WallShuffle,
    HubPower,
    PowerAction,  // id: "logout", "reboot" or "poweroff"
    PowerMenu,    // the menu's background
    Tile,
    Back,           // from a page to the main one
    BluetoothScan,
    BluetoothDisconnect,  // id: the device's object path
    BluetoothAccept,      // the pairing prompt's yes
    BluetoothReject,      // and its no
    BluetoothList,        // the device list's background: scrolling over it moves it
    // The Wi-Fi page. A network's id is its name.
    WifiPower,
    WifiScan,
    WifiNetwork,
    WifiDisconnect,
    WifiForget,
    WifiList,     // the list's background: scrolling over it moves it
    WifiField,    // the password field
    WifiReveal,   // shows or hides what was typed
    WifiConnect,  // sends the password
    LockSubmit,   // the arrow in the lock screen's password field
    LauncherRow,   // a row in the launcher's list; the id is its number
    LauncherClear,  // the cross in the search bar
    LauncherSetting,  // a button of a settings row; the id is the row number, a colon and what it does
    LauncherMenuItem,  // an entry of the right-click menu; the id says which
    WifiCancel,
    NetLink,  // a cable or a VPN: connects or disconnects it
    DriveOpen,
    PhoneCard,     // opens the page of phones
    PhoneRefresh,
    PhoneAction,   // "verb:device"
    DriveEject,
    Shuffle,
    Repeat,
    NotificationsClear,
    NotificationsHistory,
    NotificationsSilenced,  // the chip that opens the list of muted apps
    NotificationCard,     // the id is the notification's number
    NotificationDismiss,  // its close button
    NotificationAction,   // a button an app offered; the id is "number:key"
    NotificationMute,     // a group's bell; the id is the app
    NotificationGroupClear,
    NotificationGroup,    // a group's heading: folds it up or opens it; the id is the app
    NotificationList,     // the list's background: scrolling over it moves it
    SongCard,             // the card that announces a new song; a click sends it away
    DeviceMenu,  // the ⋮ button, which opens the device list
    DeviceList,  // that list's background
    OutputDevice,  // in the list; the id is the device's name
    InputDevice,
    // The overview. A window's id is its address; a workspace's is its number in the strip,
    // 0 being "all workspaces".
    OverviewCard,
    OverviewClose,  // the cross on a window
    OverviewSpace,
    OverviewChip,   // this monitor / all monitors
    OverviewSearch,
    // The capture overlay's bar. A mode's id is "region", "window" or "screen"; a recent
    // capture's id is its number in the list.
    CaptureMode,
    CaptureDelay,
    CaptureCopy,
    CaptureSave,
    CaptureGo,
    CaptureKind,
    CaptureMark,
    CaptureOcr,
    CaptureScroll,
    ScrollAuto,  // while a long page is being captured
    ScrollDone,
    ScrollCancel,
    MarkTool,
    MarkColor,
    MarkSize,
    MarkUndo,
    MarkRedo,
    CaptureAudioDesktop,
    CaptureAudioMic,
    Recording,
    Privacy,  // the mark for microphone and camera
    CaptureRecents,
    CaptureRecent,
    CaptureRecentOpen,
    CaptureRecentCopy,
    CaptureRecentFolder,
    CaptureRecentDelete,
    // The password prompt.
    PromptAccept,
    PromptCancel,
    PromptReveal,  // shows or hides what was typed
    PromptUser,    // someone else answers
    // The settings window. A setting's id is its key.
    SettingsPage,  // in the list of pages; the id is its number
    SettingsSearch,
    SettingsClear,
    SettingsClose,
    SettingsRow,  // a row with a switch: anywhere on it switches
    SettingsSlider,
    SettingsValue,  // the number: a click types another
    SettingsMinus,
    SettingsPlus,
    SettingsReset,
    SettingsChoice,    // opens the menu of its choices
    SettingsMenuItem,  // in that menu; the id is its number
    SettingsAction,    // a button; the id says which
    DisplayTile,       // a monitor in the arrangement; the id is its name
    HubSettings,       // in the control centre: opens the window
    // The dock. An app's id is its key; a window's card has the window's address.
    DockLauncher,
    DockItem,
    DockCard,
    DockClose,  // the cross on a card
    DeskItem,   // something on the desktop; the id is its file name
    MenuItem,   // an entry of a context menu; the id is its number
    // The question what to share. A tab's and an item's id is its number.
    ShareTab,
    ShareItem,
    ShareRemember,
    ShareCancel,
    ShareGo,
    // The login screen: its two lists, and an entry of the open one; the id is its number.
    GreeterAccounts,
    GreeterSessions,
    GreeterItem,
};

// Something the pointer can be over.
struct Control {
    ControlKind kind = ControlKind::None;
    std::string id = {};  // which workspace, player or volume, when there are several

    auto operator<=>(const Control&) const = default;
};

inline bool isClickable(const Control& control) {
    switch (control.kind) {
        case ControlKind::None:
        case ControlKind::Panel:
        case ControlKind::Privacy:
        case ControlKind::Calendar:
        case ControlKind::LevelArea:
        case ControlKind::BluetoothList:
        case ControlKind::WifiList:
        case ControlKind::LyricList:
        case ControlKind::WifiField:
        case ControlKind::WallSearch:
        case ControlKind::OverviewSearch:
        case ControlKind::SettingsSearch:
        case ControlKind::PowerMenu:
        case ControlKind::AppList:
        case ControlKind::DeviceList:
        case ControlKind::NotificationList:
        case ControlKind::TrayList: return false;
        default: return true;
    }
}

// A workspace on screen, including one that is still animating away.
struct WorkspaceView {
    WorkspaceItem item;
    Spring present;   // 0 gone, 1 fully there
    Spring selected;  // 1 when it is the current workspace
};

// The focused window as the bar shows it. It stays while the pill shrinks away.
struct WindowView {
    WindowItem item;
    std::shared_ptr<const Image> icon;  // may be missing
};

// A tray icon on screen, including one that is still shrinking away.
struct TrayView {
    TrayItem item;
    Spring present;  // 0 gone, 1 fully there
};

// The state of one bar that reacts to input, and the springs animating it.
class Interaction {
public:
    // Which device list is open in the audio popup.
    enum class Devices { None, Output, Input };

    void hover(const Control& control);
    void press();  // left button down on the hovered control
    // Left button up. Returns the control that was clicked, or one of kind None.
    Control release();
    void leave();  // the pointer left the bar
    // The wheel turned over the hovered control; positive is downwards. True if
    // that changed anything.
    bool scroll(int steps);

    // Brings the row in line with the compositor, animating the differences.
    void setWorkspaces(const std::vector<WorkspaceItem>& items);
    // Whether music is playing, which the play button's shape and the visualizer
    // follow.
    void setPlaying(bool playing);
    // How much wider the pill is for a lyric line standing in for the title: 0 or `pixels`.
    void setLyricGrow(float pixels) { lyricGrow_.setTarget(pixels); }
    // Whether the pointer is over the workspace pill: the dots swell and show their numbers.
    // True if that changed.
    bool setWorkspaceHover(bool over) {
        if (over == workspaceOver_) return false;
        workspaceOver_ = over;
        workspaceHover_.setTarget(over ? 1.0f : 0.0f);
        return true;
    }
    float workspaceHover() const { return workspaceHover_.value(); }
    // Whether the visualizer has a place in the pill.
    void setVisualizer(bool shown);
    // Whether a player exists: the bar's player part grows in and out with it.
    void setMediaPresent(bool present);
    // Whether the player popup has lyrics to make room for.
    void setLyrics(bool shown);
    // Which line is being sung, as a position in the list that glides there. A new
    // song (another id) goes there at once.
    void setLyricIndex(float index, std::uint64_t id);
    // Scrolls the lyrics by hand, by pixels, within the range the layout allows. They
    // glide back to the line being sung a few seconds later; see lyricsGlideBack().
    void scrollLyrics(float pixels, float least, float most);
    // Milliseconds until the lyrics glide back by themselves, -1 when they are not
    // scrolled; and the glide itself.
    int lyricsGlideWait() const;
    bool lyricsGlideBack();
    // Follows the song again at once.
    void resyncLyrics();
    bool lyricsScrolled() const { return lyricScrollTarget_ != 0.0f; }

    // The focused window on this monitor, if any, with its icon and how wide its
    // title is. Grows the pill in, morphs it between titles and shrinks it away.
    void setWindow(const std::optional<WindowItem>& item, std::shared_ptr<const Image> icon,
                   float titleWidth);

    // Brings the tray icons in line with what the apps offer. Closes the menu
    // of an item that has gone.
    void setTray(const std::vector<TrayItem>& items);
    // Shows an item's menu in the right pill, in place of any other popup.
    void openMenu(const std::string& key);
    void closeMenu();
    // Whether a popup is open, and closing whichever it is.
    bool popupOpen() const { return popup_ != Popup::None; }
    void closePopup();
    // Leaves submenus that no longer exist.
    void trimMenuPath(std::size_t depth);
    // The height of the menu popup's contents.
    void setMenuHeight(float height);
    bool scrollMenu(int steps, int hidden);

    // Whether the control centre panel is open, which the hub button shows.
    void setHubOpen(bool open);

    // How many apps the audio popup has to list, and how many fit.
    void setApps(int count, int shown);
    // Moves a list by some rows, no further than `hidden` rows from its start.
    // True if it moved.
    bool scrollApps(int steps, int hidden);
    bool scrollDevices(int steps, int hidden);

    // Moves every spring forward in time.
    void advance(float seconds);
    bool moving() const;

    const Control& hovered() const { return hovered_; }
    bool pressed() const { return pressed_.kind != ControlKind::None; }
    // True while the progress bar is being dragged.
    bool scrubbing() const { return pressed_.kind == ControlKind::Seek; }
    // The slider being dragged, or a control of kind None.
    Control dragged() const;
    bool mediaOpen() const { return popup_ == Popup::Media; }
    bool powerOpen() const { return popup_ == Popup::Power; }
    // The device list that is open, or was last (while it fades away).
    Devices devices() const { return devices_; }
    bool devicesOpen() const { return devicesOpen_; }

    bool menuOpen() const { return popup_ == Popup::Tray; }
    // The item whose menu is open, or was last (while it fades away).
    const std::string& menuItem() const { return menuItem_; }
    // The submenus entered, by entry number.
    const std::vector<int>& menuPath() const { return menuPath_; }
    int menuScroll() const { return menuScroll_; }
    const std::vector<TrayView>& tray() const { return tray_; }

    // Animated values, 0 to 1 (spatial springs may overshoot slightly).
    float hoverAmount(const Control& control) const;
    float pressAmount(const Control& control) const;
    float clockPopup() const { return clockPopup_.value(); }
    float mediaPopup() const { return mediaPopup_.value(); }
    float audioPopup() const { return audioPopup_.value(); }
    float powerPopup() const { return powerPopup_.value(); }
    float deviceList() const { return deviceList_.value(); }
    float hubOpen() const { return hubOpen_.value(); }
    float trayPopup() const { return trayPopup_.value(); }
    float menuHeight() const { return menuHeight_.value(); }
    // Runs from 1 or -1 to 0 as a submenu, or the menu before it, slides in.
    float menuSlide() const { return menuSlide_.value(); }
    // Rows of apps the audio popup has room for.
    float appRows() const { return appRows_.value(); }
    int appScroll() const { return appScroll_; }
    int deviceScroll() const { return deviceScroll_; }
    float playing() const { return playing_.value(); }
    float lyricGrow() const { return lyricGrow_.value(); }
    float visualizer() const { return visualizer_.value(); }
    float mediaPresent() const { return mediaPresent_.value(); }
    float lyrics() const { return lyrics_.value(); }
    float lyricPosition() const { return lyricPosition_.value(); }
    float lyricScroll() const { return lyricScroll_.value(); }
    // The month the calendar shows, in months from the current one.
    int monthOffset() const { return monthOffset_; }
    // Runs from 1 or -1 to 0 as a newly chosen month slides in.
    float monthSlide() const { return monthSlide_.value(); }
    // How far the calendar popup has turned from the month to the forecast, the day whose hours are
    // shown (-1 for the list of days) and how far that change has got (1 or -1 to 0).
    float forecast() const { return forecast_.value(); }
    int forecastDay() const { return forecastDay_; }
    // The same for a day's events: how far the popup has turned to them, the day (kept while they fade), how many
    // are scrolled past, and the one asked about before it is removed.
    float agenda() const { return agenda_.value(); }
    bool agendaOpen() const { return agendaOpen_; }
    std::int64_t agendaDay() const { return agendaDay_; }
    int agendaScroll() const { return agendaScroll_; }
    const std::string& agendaAsked() const { return agendaAsked_; }
    bool scrollAgenda(int steps, int hidden);
    float daySlide() const { return daySlide_.value(); }
    const std::vector<WorkspaceView>& workspaces() const { return workspaces_; }
    // nullptr before the first window; then it stays, fading out, until the next.
    const WindowView* window() const { return window_ ? &*window_ : nullptr; }
    float windowPresent() const { return windowPresent_.value(); }
    float windowTitleWidth() const { return windowTitle_.value(); }

private:
    // A bar shows at most one popup at a time.
    enum class Popup { None, Clock, Media, Audio, Tray, Power };

    struct Button {
        Spring hover{theme::springEffects};
        Spring press{theme::springFastSpatial};
    };

    void toggle(Popup popup);
    void toggleDevices(Devices devices);
    void showMonth(int offset);
    void updateTargets();

    Control hovered_;
    Control pressed_;
    Popup popup_ = Popup::None;
    bool isPlaying_ = false;
    bool hasVisualizer_ = false;
    bool hasMedia_ = false;
    bool mediaKnown_ = false;
    bool hasWorkspaces_ = false;
    bool hasTray_ = false;
    std::string menuItem_;
    std::vector<int> menuPath_;
    int menuScroll_ = 0;
    int monthOffset_ = 0;
    bool forecastOpen_ = false;
    int forecastDay_ = -1;
    bool agendaOpen_ = false;
    std::int64_t agendaDay_ = 0;
    int agendaScroll_ = 0;
    std::string agendaAsked_;
    Devices devices_ = Devices::None;
    bool devicesOpen_ = false;
    int appScroll_ = 0;
    int deviceScroll_ = 0;

    std::map<Control, Button> buttons_;  // only those recently touched
    std::vector<WorkspaceView> workspaces_;
    std::vector<TrayView> tray_;
    std::optional<WindowView> window_;
    Spring windowPresent_{theme::springSpatial};
    Spring windowTitle_{theme::springSpatial};
    Spring clockPopup_{theme::springSpatial};
    Spring mediaPopup_{theme::springSpatial};
    Spring playing_{theme::springFastSpatial};
    Spring lyricGrow_{theme::springFastSpatial};
    Spring workspaceHover_{theme::springFastSpatial};
    bool workspaceOver_ = false;
    Spring monthSlide_{theme::springSpatial};
    Spring forecast_{theme::springEffects};
    Spring agenda_{theme::springEffects};
    Spring daySlide_{theme::springSpatial};
    Spring visualizer_{theme::springSpatial};
    Spring mediaPresent_{theme::springSpatial};
    Spring lyrics_{theme::springSpatial};
    Spring lyricPosition_{theme::springSpatial};
    Spring lyricScroll_{theme::springSpatial};
    bool hasLyrics_ = false;
    std::uint64_t lyricsId_ = 0;
    float lyricScrollTarget_ = 0;
    std::chrono::steady_clock::time_point lyricScrolledAt_{};
    Spring audioPopup_{theme::springSpatial};
    Spring powerPopup_{theme::springSpatial};
    Spring hubOpen_{theme::springSpatial};
    bool hubShown_ = false;
    Spring deviceList_{theme::springFastSpatial};
    Spring appRows_{theme::springSpatial};
    Spring trayPopup_{theme::springSpatial};
    Spring menuHeight_{theme::springSpatial};
    Spring menuSlide_{theme::springSpatial};
};
