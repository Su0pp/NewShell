#pragma once

#include <array>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "audio.hpp"
#include "bluetooth.hpp"
#include "wifi.hpp"
#include "links.hpp"
#include "drives.hpp"
#include "phone.hpp"
#include "cava.hpp"
#include "lyrics.hpp"
#include "media.hpp"
#include "notifications.hpp"
#include "power.hpp"
#include "sysmon.hpp"
#include "renderer.hpp"
#include "text.hpp"
#include "tray.hpp"
#include "ui.hpp"

struct Shape {
    Rect rect;
    Radii radii;
    theme::Color color;
};

// A line that waves, on screen coordinates; y is its middle.
struct Wave {
    float x, y, width, amplitude, wavelength, phase, thickness;
    theme::Color color;
};

// A square picture with rounded corners.
struct Picture {
    Rect rect;
    float radius;
    std::shared_ptr<const Image> image;
    float opacity = 1.0f;
    bool fill = false;  // cover the rectangle without stretching, cutting what does not fit
};

// Text or an icon in a box, centred unless aligned left. Longer text is cut off
// with an ellipsis.
struct Label {
    Rect box;
    std::string text;
    TextStyle style;
    float opacity = 1.0f;
    bool alignLeft = false;
};

// How a window's title is drawn, which the bar needs to measure it.
TextStyle windowTitleStyle();

// The live values the bar displays.
// The colours of a cover, for tinting the player card.
struct CoverTint {
    theme::Color accent;  // bright: the play button, the lyric line, the artist
    theme::Color base;    // dark: what the blurred cover is dimmed with
    theme::Color soft;    // muted: softer buttons
};

// The weather, worded for the calendar popup and the lock screen.
struct WeatherView {
    bool shown = false;
    std::string glyph, temperature, words;  // "󰖐", "-3°", "Cloudy"
    std::string range;                       // today's high and low: "H 1° · L -5°"
    std::string feels;                       // "Feels like -8°"
    std::string place;                       // when the location was picked by name
    std::string feelsShort;                  // "-8°"
    struct Hour {
        std::string time, glyph, temperature, rain;  // "15:00", ..., "-3°", "40%" (empty under 20 %)
    };
    struct Day {
        std::string name, date, glyph, words, high, low, rain;  // "Today", "12 Dec", ..., "1°", "-5°", "80%"
        float highValue = 0, lowValue = 0;  // in the shown unit, for the range bars
        std::vector<Hour> hours;            // every three hours (today: from now)
    };
    std::vector<Day> days;  // today first, up to six
    float coldest = 0, warmest = 0;
};

class Renderer;
// How many rows a line wraps to, small and large (when it is sung), and its romanized one likewise
// (0 when it has none or they are switched off).
struct LyricRows {
    int small = 1, large = 1, romanSmall = 0, romanLarge = 0;
};

// A day's events in the calendar popup.
struct AgendaView {
    std::string title;
    struct Row {
        std::string title, about, uid;
        int source = 0;  // whose, for the colour
        bool own = false;
    };
    std::vector<Row> rows;
};
constexpr int agendaRows = 4;  // as many as fit
// The colour of a calendar, by its place in the list.
theme::Color calendarColour(int source);

struct BarState {
    float scale = 1;  // real pixels to a logical one
    std::string time;
    std::string weekday;
    std::string date;
    std::string shortDate;  // in the bar, left of the time
    std::chrono::year_month_day today;
    WeatherView weather;
    const std::vector<std::vector<int>>* marks = nullptr;  // whose events the shown month's 42 days have
    AgendaView agenda;
    bool atBottom = false;
    MediaState media;
    int unread = 0;     // notifications waiting, for the hub button's dot
    bool dnd = false;   // Do Not Disturb, which the hub button's bell shows
    std::optional<int> recording;  // seconds recorded so far while the screen is being recorded
    // Who listens to a microphone and who has a camera open: names, and how wide they are.
    struct InUse {
        bool shown = false, muted = false;
        std::string names;
        float width = 0;
    };
    InUse microphone, camera;
    std::optional<float> scrub;  // where the progress bar is being dragged to
    std::optional<Cava::Levels> levels;  // empty without a visualizer
    const AudioState* audio = nullptr;
    const PowerState* power = nullptr;  // null without a battery
    std::map<std::uint32_t, std::shared_ptr<const Image>> appIcons;  // playing apps by stream index; none found = missing
    const TrayMenu* menu = nullptr;  // of the tray item whose menu popup shows
    // The player popup's lyrics, and how many rows each line wraps to at its two sizes.
    LyricList lyrics;
    std::shared_ptr<const std::vector<LyricRows>> lyricRows;
    bool lyricsInBar = false;  // the pill shows the line being sung instead of the title
    std::string pillLyric;     // what of the line fits the pill now
    std::size_t pillLit = 0;   // how much of that is sung (word timing)
    std::shared_ptr<const Image> blurred;  // the cover, blurred, for the player popup's background
    std::optional<CoverTint> tint;
    bool lyricsBig = false;    // the popup's bigger layout, for a wide monitor
    bool lyricsRoom = false;   // ... or could: the pill keeps room for one
    float titleWidth = 0;      // how wide the title or lyric shown in the pill is
};

// How the popup sets its lyrics: text styles for a line that is not sung and one that is,
// and the width they wrap to. The bar measures with these.
// The player popup is bigger with lyrics on a monitor that has the room.
constexpr float lyricRoomyBar = 1600;
constexpr float lyricWidth(bool big) { return big ? 360 : 300; }
TextStyle lyricStyle(bool current);
// The same line in Latin letters, under it.
TextStyle lyricRomanStyle(bool current);
std::shared_ptr<const std::vector<LyricRows>> measureLyrics(const Renderer& measure, const LyricLines& lines, float width, bool lock,
                                                             bool romanized);
// The title in the bar's player pill.
TextStyle pillTitleStyle();
// The launcher's search text.
TextStyle launcherQueryStyle();
TextStyle switcherQueryStyle();
TextStyle launcherValueStyle();  // a setting's value, to measure what is typed into it
TextStyle launcherMenuStyle();   // the entries of the launcher's menus
TextStyle overviewQueryStyle();
// How much wider the pill gets for a lyric line.
constexpr float pillLyricGrow = 96;
constexpr float pillLyricRoom = 104 + pillLyricGrow - 4;  // the width a lyric part may take
// The lock screen player's lyrics: its own sizes and width.
constexpr float lockLyricWidth = 380;
TextStyle lockLyricStyle(bool current);

// Null for a grey or empty cover, which keeps the theme's colours.
std::optional<CoverTint> coverTint(const Image& cover);
// A small blurred copy of a cover, to stretch behind the player card.
std::shared_ptr<const Image> blurredCover(const Image& cover);

// One notification as the panel and the toasts draw it.
struct NotificationView {
    std::uint32_t id = 0;
    std::string app, summary, body, time;
    std::shared_ptr<const Image> icon;  // may be missing
    int urgency = 1;
    // The app's buttons, without the "default" one which is the click itself.
    std::vector<std::pair<std::string, std::string>> actions;
    int bodyLines = 0;       // how many lines the body wraps to
    bool clickable = false;  // has a default action
    int more = 0;            // a toast: how many others from the same app are folded into it
};
// The renderer measures how many lines the body wraps to.
NotificationView viewOf(const Notification& note, const Renderer& renderer);

// The panel's notification list.
struct NotesView {
    bool history = false;  // showing what was dismissed
    bool silenced = false; // showing the muted apps instead
    std::vector<std::string> silencedApps;  // every muted app, even with nothing listed
    std::vector<NotificationView> items;  // newest first
    std::set<std::string> muted;          // apps whose toasts stay away
    std::set<std::string> folded;         // apps whose list shows only the newest
    int scroll = 0;                       // rows scrolled past
    std::size_t listed = 0, kept = 0;     // how many are listed and in the history
};

// The toasts on their surface: each one grows in (present 0 to 1) and shrinks away.
struct ToastCard {
    NotificationView note;
    float present = 1;
};
struct ToastState {
    bool atBottom = false;
    std::vector<ToastCard> cards;
    float scale = 1;  // real pixels to a logical one
};

// The card that drops in when a new song starts.
constexpr float songCardWidth = 486;
constexpr float songCardHeight = 84;
constexpr float songSurfaceMargin = 12;  // room around the card on its surface
struct SongState {
    bool atBottom = false;
    MediaState media;
    std::shared_ptr<const Image> blurred;  // the cover, blurred, as the background
    std::optional<CoverTint> tint;         // colours from the cover
    float present = 0;                     // 0 away, 1 shown; a little over while it springs
};

// The password being typed for a network, as the Wi-Fi page draws it.
struct WifiPrompt {
    bool open = false;
    std::string ssid;
    std::string shown;      // the part of the text in view: dots, or the text itself
    float caretX = 0;       // where the caret is within that, from the left
    bool empty = true;
    bool revealed = false;
    bool ready = false;     // long enough to send
};
// How the text in that field is set; the panel measures with it.
TextStyle wifiFieldStyle();
constexpr float wifiFieldTextWidth = 220;  // room for the typed text

// What the control centre shows, and how far its motion has got.
struct HubState {
    float scale = 1;  // real pixels to a logical one
    bool atBottom = false;
    std::string user, uptime;
    const AudioState* audio = nullptr;
    bool backlight = false;
    float brightness = 0;
    BluetoothState bluetooth;
    int bluetoothScroll = 0;  // devices scrolled past on the Bluetooth page
    std::string bluetoothTyped;  // what has been typed for a pairing code
    WifiState wifi;
    LinksState links;     // cables and VPNs, listed above the networks
    struct DriveRow {
        Drives::Volume volume;
        std::string detail;  // "12 GB free of 64 GB"
        bool last = true;    // the drive's last volume: it carries the eject button
    };
    std::vector<DriveRow> drives;
    int wifiScroll = 0;  // rows scrolled past on the Wi-Fi page
    PhoneState phone;
    bool phonePage = false;     // the sliding page is the phones'
    std::string phoneAsked;     // the device whose unpairing waits for a second click
    bool wifiPage = false;  // which page the sliding one is: Wi-Fi, or else Bluetooth
    WifiPrompt prompt;
    bool night = false;
    bool dnd = false;
    bool game = false;        // game mode
    bool gameAuto = false;    // on because of a fullscreen window
    bool caffeine = false;
    bool caffeineAvailable = false;
    std::array<float, 6> tiles{};  // how "on" each tile is: wifi, bluetooth, dnd, night, game mode, caffeine
    NotesView notes;
    const SystemStats* system = nullptr;  // null when the card is off
    MediaState media;
    LyricView lyric;  // the line being sung, in place of the artist
    std::shared_ptr<const Image> blurred;  // the cover, blurred, for the player's background
    std::optional<CoverTint> tint;
    std::optional<float> scrub;
    // 0 to 1, and a little over while a spring overshoots
    float slide = 0;  // the panel coming in from the right
    float page = 0;   // 0 the main page, 1 Bluetooth
    float power = 0;  // the power menu
};

struct HitArea {
    Rect rect;
    Control control;
};

// Something that covers what was drawn before it, labels included.
struct Layer {
    std::vector<Shape> shapes;
    std::vector<Wave> waves;
    std::vector<Picture> pictures;
    std::vector<Label> labels;
};

// What one bar shows: shapes in drawing order, pictures over them and labels on
// top, then the layers above all that, the areas that take pointer input and
// which control is where.
struct Scene {
    std::vector<Shape> shapes;
    std::vector<Wave> waves;
    std::vector<Picture> pictures;
    std::vector<Label> labels;
    // The cover blurred behind the player popup: drawn after the first `backdropAt` shapes (the
    // popup's own panel) and before the rest, with `backdropShade` over it.
    std::shared_ptr<const Image> backdrop;
    Rect backdropRect{};
    float backdropRadius = 0, backdropOpacity = 0;
    theme::Color backdropShade{0, 0, 0, 0};
    std::size_t backdropAt = 0;
    Layer status;      // the right pill and its popups
    Layer deviceList;  // the audio popup's dropdown
    Layer top;         // above everything: the power menu
    Layer over;        // and above that: a window being dragged in the overview
    Layer list;        // the launcher's rows: drawn inside `listClip` only, and below `top`
    Rect listClip{};
    std::vector<Rect> pills;
    Rect workspacePill{};  // the workspace pill as drawn; its width is 0 without one
    std::vector<Rect> popupPanels;  // popups as drawn; a click outside them closes the open one
    std::vector<HitArea> hits;  // later entries lie on top
    std::vector<Rect> meters;   // where the visualizer's bars move
    int hiddenApps = 0;         // rows the app list can be scrolled by
    int hiddenDevices = 0;      // likewise in the device list
    int hiddenEntries = 0;      // and in a tray menu
    int hiddenEvents = 0;  // of a day in the calendar popup
    int hiddenDevicesBt = 0;    // and on the control centre's Bluetooth page
    int hiddenNetworks = 0;     // and on its Wi-Fi page
    int hiddenNotes = 0;        // and in its notification list
    // How far the player popup's lyrics may be scrolled by hand from the sung line,
    // up (negative) and down, in pixels.
    float lyricLeast = 0, lyricMost = 0;

    Control controlAt(float x, float y) const;
    std::optional<Rect> areaOf(const Control& control) const;
};

// Whose volume an audio control is about.
std::optional<AudioTarget> audioTarget(const Control& control);

// How far a path of submenus can still be followed through a tray menu.
std::size_t trayMenuDepth(const TrayMenu* menu, const std::vector<int>& path);
// The height of the menu popup's contents: its heading and the rows that show.
float trayMenuHeight(const TrayMenu* menu, const std::vector<int>& path);

// The wallpaper switcher: a carousel of pictures, a search field and the target monitor.
struct SwitcherCard {
    int index = 0;  // position in the list shown
    std::shared_ptr<const Image> thumbnail;  // nullptr while it is made
    bool active = false;  // the wallpaper the target monitor shows now
};
struct SwitcherChip {
    std::string id;     // a monitor's name, or "all"
    std::string label;
    bool on = false;
};
struct SwitcherState {
    float slide = 0;      // 0 away, 1 shown; a little over while it springs
    float position = 0;   // the carousel's middle, in cards, gliding
    int count = 0;        // pictures listed (after the search)
    int total = 0;        // pictures in the folder
    int selected = -1;    // the card the keys are on
    std::vector<SwitcherCard> cards;  // the ones near the middle
    std::string name, detail;  // of the selected one
    std::string query;
    float selectToX = 0;  // the whole search text is selected (Ctrl+A): the width of it; 0 when not
    std::string folder;
    std::vector<SwitcherChip> chips;  // empty with a single monitor
    float scale = 1;  // real pixels to a logical one
};
// The panel's size for a surface this wide: the carousel scales down on narrow screens.
float switcherPanelWidth(float surfaceWidth);
float switcherPanelHeight(float surfaceWidth);
constexpr float switcherMargin = 12;  // around the panel on its surface
// Lays out the wallpaper switcher, which sits at the bottom of its surface.
Scene layoutSwitcher(float width, float height, const SwitcherState& state, const Interaction& ui);

// The dock: the launcher's button, the pinned apps, and after a line the others that run. Over one of them, its name or its
// windows.
namespace dock {
constexpr float depth = 72;  // how much of the screen's edge it takes
constexpr float panelHeight = 64, margin = 8, padding = 6, gap = 4, separator = 13;
constexpr float cardWidth = 280, cardHeight = 213, shotWidth = 264, shotHeight = 165;
}  // namespace dock
struct DockIcon {
    std::string key, name;
    std::shared_ptr<const Image> icon = {};  // nullptr shows a letter instead
    float x = 0;                        // its left edge, from the middle of the surface
    float present = 1, jump = 0;        // how much of it is there, and how far it hops
    bool leaving = false, focused = false;
    std::size_t windows = 0;
};
struct DockCard {
    std::string address, title;
    std::shared_ptr<const Image> shot = {};  // nullptr shows the app's icon instead
    float aspect = 1.6f;
};
struct DockPopup {
    float shown = 0;
    bool open = false;  // and takes the pointer
    float x = 0;        // its left edge, gliding from app to app
    std::string name = {};
    float nameWidth = 0;
    std::shared_ptr<const Image> icon = {};
    std::vector<DockCard> cards = {};  // with none it is only the name
    float width() const { return cards.empty() ? nameWidth + 28 : static_cast<float>(cards.size()) * dock::cardWidth + 12; }
};
struct DockState {
    float scale = 1;  // real pixels to a logical one
    bool top = false;  // at the top edge
    float shown = 1;
    float cell = 52;  // an app's place, smaller when there are many
    std::size_t pins = 0, apps = 0;
    std::vector<DockIcon> icons = {};
    std::string held = {};  // the one that is dragged, with its middle at heldX
    float heldX = 0;
    std::optional<DockPopup> popup = {};
};
struct DockScene {
    Scene scene;
    Rect panel{}, popup{};
};
DockScene layoutDock(float width, float height, const DockState& state, const Interaction& ui);

// The overview: a strip of workspaces along the top, the windows below as a grid of previews,
// and a search field under them, over a blurred picture of the screen.
struct OverviewTile {
    std::string label;  // "All workspaces", "Workspace 2"
    bool all = false;   // the first tile, which stands for every workspace
    bool selected = false;
    float drop = 0;     // 0 to 1: how much a window being dragged is over it
    int windows = 0;
    // A picture of the workspace: its windows where they sit on the monitor, back to front.
    // Empty means blocks, one per window.
    struct Mini {
        float x, y, width, height;  // fractions of the monitor
        std::shared_ptr<const Image> image;
    };
    std::vector<Mini> minis;
    float aspect = 1.6f;  // of the monitor
};
struct OverviewCard {
    std::string address, title, appId;
    Rect frame{};          // where the preview sits, in surface pixels
    float present = 1;     // 0 to 1: fades in as a window opens
    float selected = 0;    // 0 to 1: the one the keys are on
    float aspect = 1.6f;   // of the window
    std::shared_ptr<const Image> shot;  // nullptr until the first picture arrives
    std::shared_ptr<const Image> icon;
    bool dragged = false;  // being dragged: left dim where it was
};
struct OverviewState {
    float present = 0;  // 0 away, 1 shown
    std::vector<OverviewTile> tiles;
    std::vector<OverviewCard> cards;
    Rect gridArea{};  // the room for the windows; they are cut off at its edges
    float titleHeight = 0;
    std::string query;
    float caretX = 0;                      // where the cursor stands, from the text's left edge
    float selectFromX = 0, selectToX = 0;  // the selected part; empty when equal
    bool chip = false;       // there is more than one monitor
    bool monitorOnly = false;
    std::string empty;       // what to say when there are no windows
    float stripY = 0;        // top of the workspace strip
    bool dragging = false;
    float dragX = 0, dragY = 0;
    std::string dragTitle;
    std::shared_ptr<const Image> dragShot;
    float dragAspect = 1.6f;
};
// How the windows are laid out in the room between the workspace strip and the search field.
struct OverviewGrid {
    int columns = 1;
    float cardWidth = 0, cardHeight = 0;  // the preview's size
    float titleHeight = 0, gap = 0;
    Rect area{};                          // the room, including a margin for what grows past a card
    float stripY = 0;
    float searchY = 0;                    // top of the search field
    float contentHeight = 0;              // all the rows, one after the other
    float firstX = 0, firstY = 0;         // where the first card sits when not scrolled
    // How far down the rows can be scrolled.
    float scrollRange() const { return std::max(0.0f, contentHeight - area.height); }
    // The preview's rectangle for the n-th window, scrolled down by `scroll`.
    Rect frame(int index, float scroll) const;
};
// maxCardPercent: the widest a window may be, as a share of the screen's width.
OverviewGrid overviewGrid(float width, float height, int count, float maxCardPercent, bool barAtBottom);
// Each tile's width in the strip for this many tiles.
float overviewTileWidth(float surfaceWidth, int tiles);
constexpr float overviewTileHeight = 96;
constexpr float overviewTileLabel = 30;
Scene layoutOverview(float width, float height, const OverviewState& state, const Interaction& ui,
                     bool barAtBottom);

// The capture overlay: the frozen screen, dimmed except where a capture will be taken, with a bar
// of choices along the bottom.
struct CaptureRecent {
    std::string name;
    std::shared_ptr<const Image> thumbnail;  // nullptr until it has loaded
    bool video = false;
};
// One thing drawn on a screenshot: a pen stroke, an arrow, a box, a highlight, or a stroke of the
// blur or pixelate brush. The points are in surface pixels; arrows, boxes and highlights have two
// (where it began and where it ends), the pen and the brushes as many as the stroke took.
struct CaptureMark {
    enum Tool { Pen = 0, Arrow = 1, Box = 2, Highlight = 3, Blur = 4, Pixelate = 5 };
    int tool = Pen;
    int color = 0;  // an index into captureMarkColors
    int size = 1;   // an index into the tool's widths (captureMarkWidth)
    std::vector<std::pair<float, float>> points;
};
inline constexpr int captureMarkTools = 6;
inline constexpr int captureMarkSizes = 4;
inline constexpr int captureMarkColorCount = 6;
inline constexpr theme::Color captureMarkColors[captureMarkColorCount] = {
    theme::hex(0xf7768e), theme::hex(0xe0af68), theme::hex(0x9ece6a), theme::hex(0x7aa2f7), theme::hex(0xffffff), theme::hex(0x000000)};
// The brushes change the picture under them instead of drawing on it.
constexpr bool captureMarkBrush(int tool) { return tool == CaptureMark::Blur || tool == CaptureMark::Pixelate; }
// A highlight is a filled box: it has no width to choose.
constexpr bool captureMarkSized(int tool) { return tool != CaptureMark::Highlight; }
// How wide a line or a brush stroke is, in surface pixels.
constexpr float captureMarkWidth(int tool, int size) {
    constexpr float lines[captureMarkSizes] = {2, 4, 7, 12};
    constexpr float brushes[captureMarkSizes] = {14, 28, 48, 80};
    const int i = size < 0 ? 0 : size >= captureMarkSizes ? captureMarkSizes - 1 : size;
    return captureMarkBrush(tool) ? brushes[i] : lines[i];
}

struct CaptureState {
    float present = 0;  // 0 away, 1 shown
    std::string mode;   // "region", "window" or "screen"
    bool hasSelection = false;
    Rect selection{};   // in surface pixels
    float areaWidth = 0, areaHeight = 0;  // what the selection is in real pixels
    bool handles = false;                 // the selection can be resized
    std::string windowTitle;              // the window under the pointer, in window mode
    int delay = 0;                        // seconds
    bool copy = true, save = true;
    bool record = false;                      // recording a video, not taking a picture
    bool recording = false;                   // one is being made right now: the button ends it
    bool audioDesktop = true, audioMic = false;
    bool markUp = false;      // the drawing tools are on show
    int markTool = 0, markColor = 0, markSize = 1;
    // Where the next stroke would go: a dot as wide as it, under the pointer.
    bool brush = false;
    float brushX = 0, brushY = 0;
    std::vector<CaptureMark> marks;
    bool canRedo = false;
    bool recentsOpen = false;
    std::vector<CaptureRecent> recents;
    int hoveredRecent = -1;
    std::string note;  // a line in the middle: what to do, or what went wrong
};
constexpr float captureBarHeight = 64;
// Where the bar sits, so the overlay can keep a drag from starting under it.
Rect captureBarRect(float width, float height);
Scene layoutCapture(float width, float height, const CaptureState& state, const Interaction& ui);

// While a long page is being captured: the area stays open, and a bar beside it says how it goes.
struct ScrollState {
    Rect area{}, bar{};
    bool hidden = false;  // only the dimming is left
    std::string words;
    bool bad = false;
    int pictureWidth = 0, pictureHeight = 0;
    bool canAuto = false, running = false;
};
Scene layoutScroll(float width, float height, const ScrollState& state, const Interaction& ui);

// The launcher: a search bar over a scrolling list of apps, windows, actions and answers.
struct LauncherRow {
    enum class Kind { App, Calc, Window, Action, Web, Page, Clip, Emoji };
    Kind kind = Kind::App;
    std::string section;   // a heading above the row ("Favorites"), usually empty
    std::string title, subtitle;
    std::string glyph;     // in the icon font, for rows that have no picture of their own
    std::optional<theme::Color> swatch;  // the tile is this colour
    std::shared_ptr<const Image> icon;  // the app's icon; nullptr shows a letter tile instead
    bool favorite = false;
    bool cover = false;    // the picture fills its tile instead of sitting in it (a copied image)
    // A row of `:settings`: a switch, or a value with buttons to lower and raise it.
    struct Setting {
        bool present = false;
        bool toggle = false;   // a 0/1 setting, shown as a switch
        bool on = false;
        bool changed = false;  // different from the default: shows the reset button
        bool canLower = true, canRaise = true;
        std::string value;     // "20000 bytes"
        bool choice = false;   // one of a few named things, picked from a menu
        bool editing = false;  // the number is being typed: `value` is what has been typed so far
        float editWidth = 0;   // how wide that text is
        bool caret = false;
    } setting;
};
// The pane beside the clipboard list: what is selected, and facts about it.
struct LauncherPreview {
    bool image = false;
    std::string text;                              // the start of the text
    std::shared_ptr<const Image> picture;          // nullptr while loading or when it cannot be
    bool loading = false;
    std::vector<std::pair<std::string, std::string>> info;  // label and value
};
struct LauncherMenuItem {
    std::string id, label, glyph;
};
struct LauncherState {
    float present = 0;  // 0 away, 1 shown; a little over while a spring settles
    std::string query;
    float caretX = 0;  // where the cursor stands, from the text's left edge
    float selectFromX = 0, selectToX = 0;  // the selected part, the same way; empty when equal
    bool caretShown = true;  // the cursor blinks
    std::vector<LauncherRow> rows;
    int selected = 0;
    float scroll = 0;   // how far the list is scrolled, in pixels
    std::string footer; // under the last row, may be empty
    std::string empty;  // what to say when there are no rows
    // The right-click menu; empty items = closed. x and y are where it was asked for.
    std::vector<LauncherMenuItem> menu;
    float menuX = 0, menuY = 0;
    float menuWidth = 240;
    std::optional<LauncherPreview> preview;  // narrows the list to launcherPreviewListWidth
    float scale = 1;  // real pixels to a logical one
};
constexpr float launcherPanelWidth = 900;
constexpr float launcherPanelHeight = 560;
constexpr float launcherMargin = 24;  // around the panel on its surface
constexpr float launcherRowHeight = 56;
constexpr float launcherSectionHeight = 30;
constexpr float launcherFooterHeight = 40;
constexpr float launcherPreviewListWidth = 340;  // the rows' width beside the clipboard pane
constexpr float launcherFieldHeight = 52;
constexpr float launcherListInset = 6;  // the rows in their card
constexpr float launcherListTop = 8 + launcherFieldHeight + 6 + launcherListInset;  // inside the panel
constexpr float launcherListHeight = launcherPanelHeight - launcherListTop - launcherListInset - 8;
// Where a row starts in the list's content, and how tall the content is.
float launcherRowTop(const std::vector<LauncherRow>& rows, int index);
float launcherRowHeightOf(const LauncherRow& row);
float launcherContentHeight(const std::vector<LauncherRow>& rows, bool footer);
Scene layoutLauncher(float width, float height, const LauncherState& state, const Interaction& ui);

// What the lock screen shows on one monitor. The wallpaper behind it is drawn by the lock itself.
// A notification that arrived while the screen was locked: who, what and when.
struct LockNote {
    std::string app, summary, body, ago;  // ago: "now", "5m", "2h", "3d"
    std::shared_ptr<const Image> icon;  // may be missing
};

struct LockState {
    enum class Status { Idle, Checking, Wrong };
    // How wide a line of text is, for boxes that fit their text; without it a guess is used.
    std::function<float(const std::string&, const TextStyle&)> measure;
    // How far each session button is armed (log out, restart, power off): 0 to 1, a little
    // over while a spring settles. An armed button asks "Log out?" and takes the next click.
    std::array<float, 3> armed{};
    float present = 0;  // the contents coming in; a little over while a spring settles
    std::string hours, minutes, date, greeting, user;
    int typed = 0;  // characters in the password field
    Status status = Status::Idle;
    bool capsLock = false;
    float shake = 0;  // the login card's sideways offset after a wrong password, in pixels
    float phase = 0;  // seconds, for the wave in the progress bar
    // The pills at the top right; each is left out when empty.
    bool hasBattery = false;
    int battery = 0;
    bool charging = false;
    std::string wifi, bluetooth;
    MediaState media;
    std::shared_ptr<const Image> blurred;  // the cover, blurred, behind the player
    std::optional<CoverTint> tint;
    // Timed lyrics under the player, when there are some to show and they are switched on.
    LyricList lyrics;
    std::shared_ptr<const std::vector<LyricRows>> lyricRows;  // lines each lyric takes, small and large
    bool lyricsOn = false;
    std::vector<LockNote> notes;  // newest first
    WeatherView weather;  // top left
};

// Lays out the lock screen for a monitor of the given size.
// The login screen: the lock screen's clock and card, with who logs in and what is started.
constexpr int greeterRows = 6;  // of a list that show at once
struct GreeterState {
    std::function<float(const std::string&, const TextStyle&)> measure;
    std::array<float, 3> armed{};  // suspend, restart, power off
    float present = 0, shake = 0, fade = 0;
    std::shared_ptr<const Image> backdrop;
    std::string hours, minutes, date, user, placeholder, text, note, session;
    int typed = 0;
    bool visible = false, asksName = false, bad = false, capsLock = false, preview = false;
    // The open list.
    bool accountsOpen = false, sessionsOpen = false;
    std::vector<std::string> items;
    int cursor = 0, first = 0, chosen = 0;
};
Scene layoutGreeter(float width, float height, const GreeterState& state, const Interaction& ui);
Scene layoutLock(float width, float height, const LockState& state, const Interaction& ui);

// The password prompt: a card in the middle of a dimmed screen.
struct PromptState {
    float present = 0, shake = 0;
    std::string message, command, action, user, prompt, error, info;
    std::string text;  // what was typed, when it is shown
    std::shared_ptr<const Image> icon;
    int messageLines = 1, commandLines = 1, typed = 0;
    bool canSwitch = false, canReveal = true, revealed = false, checking = false, stopped = false, capsLock = false;
};
inline constexpr float promptWidth = 440;
inline constexpr float promptTextWidth = promptWidth - 48;
TextStyle promptMessageStyle();
TextStyle privacyStyle();  // the names beside the microphone and camera marks
TextStyle promptCommandStyle();
Scene layoutPrompt(float width, float height, const PromptState& state, const Interaction& ui);

// The colour picker's magnifier beside the pointer.
struct PickerState {
    bool shown = false;
    float x = 0, y = 0;
    int across = 11;                    // pixels in a row of it
    std::vector<theme::Color> pixels;   // row by row
    std::string code;                   // the middle one, as it will be copied
};
Scene layoutPicker(float width, float height, const PickerState& state, const Interaction& ui);

// Lays out the song card for a surface of the given size.
Scene layoutSong(float width, float height, const SongState& state, const Interaction& ui);

// The on-screen display: a pill near the bottom edge that is either a card (icon, title, small
// line under it) or a volume bar, and morphs between the two.
struct OsdState {
    bool atBottom = false;
    float present = 0;  // 0..1: slides up and fades in
    float bar = 0;      // 0 card, 1 volume bar
    float level = 0;    // the bar's fill, 0..1
    bool muted = false;
    bool on = true;  // a card for something that is on (accent) or off
    float cardWidth = 170;
    std::optional<theme::Color> swatch;  // the card's tile is this colour
    std::string glyph, title, subtitle, percent;
};
constexpr float osdSurfaceWidth = 460;
constexpr float osdSurfaceHeight = 110;
constexpr float osdBarWidth = 314;
constexpr float osdCardHeight = 64;
TextStyle osdTitleStyle();
TextStyle osdSubtitleStyle();
// The card's width for its text.
float osdCardWidthFor(float titleWidth, float subtitleWidth);
// The glyph for a Bluetooth device kind, and the volume glyph.
const char* osdBluetoothGlyph(const std::string& kind);
const char* osdVolumeGlyph(float level, bool muted);
Scene layoutOsd(float width, float height, const OsdState& state, const Interaction& ui);

// Lays out the toasts for a surface of the given size.
Scene layoutToasts(float width, float height, const ToastState& state, const Interaction& ui);

// Lays out the control centre for a surface of the given size.
Scene layoutHub(float width, float height, const HubState& state, const Interaction& ui);
constexpr float hubPanelWidth = 420;
constexpr float hubSurfaceWidth = hubPanelWidth + 24;

// Lays out one frame for a surface of the given size.
Scene layoutBar(float width, float height, const BarState& state, const Interaction& ui);
