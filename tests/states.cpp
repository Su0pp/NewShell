#include "states.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <memory>

#include "config.hpp"
#include "settings_page.hpp"

namespace {

std::shared_ptr<const Image> picture(int width = 64, int height = 0, unsigned char red = 200) {
    auto image = std::make_shared<Image>();
    image->id = 1000 + static_cast<unsigned>(width) * 7 + red;
    image->version = 1;
    image->size = width;
    image->height = height;
    const int rows = height > 0 ? height : width;
    image->pixels.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(rows) * 4);
    for (std::size_t i = 0; i < image->pixels.size(); i += 4) {
        image->pixels[i] = red;
        image->pixels[i + 1] = static_cast<unsigned char>(i / 4 % 200);
        image->pixels[i + 2] = 90;
        image->pixels[i + 3] = 255;
    }
    return image;
}

const std::string longText = "A rather long name that does not fit in the room that there is for it, whatever the size";

void rest(Interaction& ui) {
    for (int i = 0; i < 400; ++i) ui.advance(1.0f / 60);
}
void click(Interaction& ui, const Control& control) {
    ui.hover(control);
    ui.press();
    ui.release();
}

MediaState song(bool full = true) {
    MediaState m;
    m.available = true;
    m.title = full ? "Everything in Its Right Place" : longText;
    m.artist = full ? "Somebody" : longText;
    m.album = full ? "An Album" : "";
    m.playing = full;
    m.canPrevious = full;
    m.canNext = m.canToggle = true;
    m.canSeek = full;
    m.shuffle = full;
    m.repeat = full ? 2 : 1;
    m.length = full ? 251 : 0;
    m.position = 100;
    if (full) {
        m.art = picture(300);
        m.players = {{"a", "Kaiku", true}, {"b", "Zen Browser", false}, {"c", "Spotify", false}};
        m.kaiku = true;
    }
    return m;
}

LyricList lyrics(int index, bool words) {
    auto lines = std::make_shared<LyricLines>();
    for (int i = 0; i < 24; ++i) {
        lines->text.push_back(i % 5 == 4 ? longText : std::format("Line number {} of the song", i));
        lines->roman.push_back(i % 3 == 1 ? "raten no moji de" : "");
        lines->time.push_back(i * 4000.0);
    }
    lines->synced = true;
    lines->wordSynced = words;
    lines->id = 7;
    LyricList list;
    list.index = index;
    if (index >= 0) {
        list.current.loaded = true;
        list.current.text = lines->text[static_cast<std::size_t>(index)];
        list.current.wordLit = words;
        list.current.litBytes = words ? 9 : 0;
        list.current.romanLitBytes = words ? 4 : 0;
    }
    list.lines = lines;
    return list;
}
std::shared_ptr<const std::vector<LyricRows>> lyricRows() {
    auto rows = std::make_shared<std::vector<LyricRows>>();
    for (int i = 0; i < 24; ++i) rows->push_back({i % 5 == 4 ? 3 : 1, i % 5 == 4 ? 4 : 1, i % 3 == 1 ? 1 : 0, i % 3 == 1 ? 1 : 0});
    return rows;
}

CoverTint tint() { return {theme::hex(0xff8a9a), theme::hex(0x301018), theme::hex(0x804050)}; }

WeatherView weather() {
    WeatherView w;
    w.shown = true;
    w.glyph = "\U000F0590";
    w.temperature = "-3°";
    w.words = "Partly cloudy";
    w.range = "H 1° · L -5°";
    w.feels = "Feels like -8°";
    w.feelsShort = "-8°";
    w.place = "Helsinki";
    w.coldest = -9;
    w.warmest = 4;
    for (int i = 0; i < 6; ++i) {
        WeatherView::Day day{i == 0 ? "Today" : "Wednesday", "12 Dec", "\U000F0590", "Cloudy", "1°", "-5°", i % 2 ? "80%" : "", 1.0f + i % 3, -5.0f - i % 4, {}};
        for (int h = 0; h < 8; ++h) day.hours.push_back({std::format("{:02}:00", h * 3), "\U000F0590", "-3°", h % 2 ? "40%" : ""});
        w.days.push_back(day);
    }
    return w;
}

const AudioState& audio(int apps) {
    static AudioState many, none, off;
    if (many.outputs.empty()) {
        many.connected = none.connected = true;
        for (int i = 0; i < 9; ++i) many.outputs.push_back({static_cast<unsigned>(i), std::format("out{}", i), i == 1 ? longText : "Speakers", 0.3f + 0.1f * i, i == 0});
        many.inputs = {{20, "mic", "Microphone", 0.8f, true}, {21, "other", "Headset", 1.2f, false}};
        many.defaultOutput = "out1";
        many.defaultInput = "mic";
        for (int i = 0; i < 7; ++i) many.apps.push_back({static_cast<unsigned>(30 + i), i == 2 ? longText : "Zen Browser", 0.2f * i, i == 1, "zen", "zen", 0, "Zen"});
        none.outputs = {{0, "out", "Speakers", 0, true}};
        none.defaultOutput = "out";
    }
    return apps < 0 ? off : apps == 0 ? none : many;
}

const PowerState& power(int which) {
    static PowerState draining, charging, pc;
    if (draining.devices.empty()) {
        draining = {true, 18, PowerState::Status::Discharging, false, 11.5, 95, 88, true, "balanced", {"power-saver", "balanced", "performance"}, {}};
        draining.devices = {{"m", "Mouse", "input-mouse", 12, false}, {"k", longText, "input-keyboard", 70, true}, {"p", "Pixel 8", "phone", 55, false}};
        charging = {true, 80, PowerState::Status::Charging, true, 40, 30, -1, true, "performance", {"balanced", "performance"}, {}};
        pc.available = false;
        pc.devices = {{"m", "Mouse", "input-mouse", 100, false}};
        pc.hasProfiles = false;
    }
    return which == 0 ? draining : which == 1 ? charging : pc;
}

const TrayMenu& menu(bool loaded) {
    static TrayMenu full, empty;
    if (full.root.children.empty()) {
        full.loaded = true;
        for (int i = 0; i < 22; ++i) {
            TrayEntry e;
            e.id = i;
            e.label = i == 3 ? longText : std::format("Entry {}", i);
            e.separator = i % 6 == 5;
            e.mark = i == 1 ? TrayEntry::Mark::Check : i == 2 ? TrayEntry::Mark::Radio : TrayEntry::Mark::None;
            e.checked = i <= 2;
            e.enabled = i != 4;
            if (i == 6) e.icon = picture(16);
            if (i == 0) {
                e.submenu = true;
                for (int c = 0; c < 3; ++c) {
                    TrayEntry child;
                    child.id = 100 + c;
                    child.label = std::format("Inner {}", c);
                    e.children.push_back(child);
                }
            }
            full.root.children.push_back(e);
        }
    }
    return loaded ? full : empty;
}

const std::vector<std::vector<int>>& marks() {
    static std::vector<std::vector<int>> all;
    if (all.empty())
        for (int i = 0; i < 42; ++i) all.push_back(i % 7 == 2 ? std::vector<int>{0, 1, 2, 3} : i % 5 == 0 ? std::vector<int>{i % 7} : std::vector<int>{});
    return all;
}

struct BarOptions {
    std::string popup = {};  // "", "clock", "forecast", "hours", "agenda", "media", "volume", "battery", "tray", "submenu"
    std::string from = {};   // the popup that was open before it
    bool bottom = false, media = true, lyrics = false, big = false, pillLyric = false, busy = true, other = false;
    int line = 5;      // the lyric being sung
    bool lyricsLate = false;  // they come, or go, while the popup is already open
    float scale = 1;
    float settle = 0;  // seconds after the popup was asked for; 0: until it rests
};

Scene bar(float width, float height, const BarOptions& o) {
    BarState s;
    s.scale = o.scale;
    s.time = "21:48";
    s.weekday = "Saturday";
    s.date = "26 December 2026";
    s.shortDate = "Sat, 26/12";
    s.today = std::chrono::year{2026} / 12 / 26;
    s.weather = o.other ? WeatherView{} : weather();
    s.marks = &marks();
    s.agenda.title = "Saturday 26 December";
    for (int i = 0; i < (o.other ? 0 : 7); ++i) s.agenda.rows.push_back({i == 1 ? longText : "Dentist", "9:00 – 10:00", std::format("uid{}", i), i, i % 2 == 0});
    s.atBottom = o.bottom;
    if (o.media) s.media = song(!o.other);
    s.unread = o.busy ? 3 : 0;
    s.dnd = o.other;
    if (o.busy) s.recording = 75;
    if (o.busy) {
        s.microphone = {true, o.other, "Discord", 60};
        s.camera = {true, false, "OBS", 30};
    }
    if (o.media && !o.other) {
        s.levels.emplace();
        for (std::size_t i = 0; i < s.levels->size(); ++i) (*s.levels)[i] = static_cast<float>(i % 10) / 10;
        s.blurred = picture(64, 0, 90);
        s.tint = tint();
    }
    s.audio = &audio(o.other ? 0 : 1);
    s.power = &power(o.other ? 1 : 0);
    s.appIcons[30] = picture(32);
    s.menu = &menu(!o.other);
    if (o.lyrics || o.lyricsLate) {
        s.lyrics = lyrics(o.line, !o.other);
        s.lyricRows = lyricRows();
        s.lyricsBig = o.big;
        s.lyricsRoom = o.big;
    }
    if (o.pillLyric) {
        s.lyricsInBar = true;
        s.pillLyric = "Just get loose swaying";
        s.pillLit = 9;
        s.titleWidth = 170;
    }

    Interaction ui;
    ui.setWorkspaces({{"1", "1", 1, false}, {"2", "2", 2, true}, {"3", "3", 3, false}, {"web", "web", 0, false}});
    if (o.busy) ui.setWindow(WindowItem{"w", "zen", o.other ? longText : "Claude", 1}, o.other ? nullptr : picture(20), o.other ? 600.0f : 80.0f);
    std::vector<TrayItem> tray;
    for (int i = 0; i < (o.busy ? 4 : 0); ++i) tray.push_back({std::format("t{}", i), "App", i == 2 ? nullptr : picture(16), true, false});
    ui.setTray(tray);
    ui.setMediaPresent(o.media);
    ui.setPlaying(o.media && !o.other);
    ui.setVisualizer(o.media && !o.other);
    ui.setLyrics(o.lyrics);
    ui.setLyricIndex(static_cast<float>(o.line), 7);
    if (o.pillLyric) ui.setLyricGrow(pillLyricGrow);
    ui.setApps(static_cast<int>(s.audio->apps.size()), 4);
    ui.setHubOpen(o.other);
    rest(ui);
    ui.setWorkspaceHover(o.busy);
    ui.setMenuHeight(trayMenuHeight(s.menu, {}));
    if (o.from == "clock") {
        click(ui, {ControlKind::Clock});
        rest(ui);
    }
    if (o.popup == "clock" || o.popup == "forecast" || o.popup == "hours" || o.popup == "agenda" || o.popup == "month") click(ui, {ControlKind::Clock});
    if (o.popup == "month") click(ui, {ControlKind::MonthNext});
    if (o.popup == "forecast" || o.popup == "hours") click(ui, {ControlKind::WeatherOpen});
    if (o.popup == "hours") click(ui, {ControlKind::WeatherDay, "0"});
    if (o.popup == "agenda") {
        click(ui, {ControlKind::CalendarDay, "20813"});
        click(ui, {ControlKind::AgendaRemove, "uid0"});
    }
    if (o.popup == "media") click(ui, {ControlKind::Title});
    if (o.popup == "volume" || o.popup == "devices") click(ui, {ControlKind::Volume});
    if (o.popup == "devices") click(ui, {ControlKind::DeviceMenu, "out"});
    if (o.popup == "battery") click(ui, {ControlKind::Battery});
    if (o.popup == "tray" || o.popup == "submenu") ui.openMenu("t0");
    if (o.popup == "submenu") click(ui, {ControlKind::TraySubmenu, "0"});
    if (o.lyricsLate) {
        rest(ui);
        ui.setLyrics(!o.lyrics);
    }
    if (o.settle > 0) {
        for (float t = 0; t < o.settle; t += 1.0f / 60) ui.advance(1.0f / 60);
    } else {
        rest(ui);
    }
    ui.hover({ControlKind::Play});
    ui.advance(0.05f);
    return layoutBar(width, height, s, ui);
}

NotificationView note(unsigned id, const std::string& app, int lines, bool buttons = false) {
    NotificationView n;
    n.id = id;
    n.app = app;
    n.summary = id % 3 == 0 ? longText : "A title";
    n.body = lines > 1 ? longText + " " + longText : lines == 1 ? "Some words" : "";
    n.time = "5m";
    n.bodyLines = lines;
    n.urgency = id % 4 == 0 ? 2 : 1;
    n.clickable = id % 2 == 0;
    if (id % 3 != 1) n.icon = picture(48);
    if (buttons) n.actions = {{"reply", "Reply"}, {"read", "Mark as read"}, {"more", "More"}};
    n.more = id % 5 == 0 ? 3 : 0;
    return n;
}

HubState hub() {
    HubState s;
    s.user = "su0pp";
    s.uptime = "up 14 h 59 min";
    s.audio = &audio(1);
    s.backlight = true;
    s.brightness = 1;
    s.bluetooth.available = s.bluetooth.powered = true;
    s.wifi.available = s.wifi.enabled = true;
    s.wifi.networks = {{"Home", 90, WifiState::Security::Password, true, true, false}};
    s.caffeineAvailable = true;
    s.tiles = {1, 1, 0, 1, 0, 0.4f};
    s.night = true;
    s.slide = 1;
    return s;
}

const SystemStats& stats(bool all) {
    static SystemStats on, off;
    if (!on.cpuKnown) {
        on.cpuKnown = on.memKnown = on.gpuKnown = true;
        on.cpu = 0.31f;
        on.cpuTemp = 66;
        on.mem = 0.18f;
        on.memUsed = 8.4;
        on.memTotal = 47;
        on.gpu = 0.99f;
        on.gpuTemp = 60;
        on.vramUsed = 2;
        on.vramTotal = 12;
        on.gpuName = "RTX";
        for (int i = 0; i < 40; ++i) {
            on.cpuHistory.push_back(static_cast<float>(i % 9) / 9);
            on.memHistory.push_back(0.2f);
            on.gpuHistory.push_back(static_cast<float>(i % 4) / 4);
        }
    }
    return all ? on : off;
}

void addHub(std::vector<View>& views, const std::string& name, const std::function<void(HubState&)>& change, bool settled = true,
            std::vector<float> heights = {900, 1380}) {
    for (const float height : heights) {
        views.push_back({std::format("hub/{} {}", name, height), hubSurfaceWidth, height, [=] {
                             HubState s = hub();
                             change(s);
                             Interaction ui;
                             ui.hover({ControlKind::HubLock});
                             ui.advance(0.1f);
                             return layoutHub(hubSurfaceWidth, height, s, ui);
                         }, settled});
    }
}

void hubs(std::vector<View>& views) {
    addHub(views, "plain", [](HubState&) {});
    const auto full = [](HubState& s) {
        s.system = &stats(true);
        s.media = song();
        s.blurred = picture(64, 0, 90);
        s.tint = tint();
        s.phone.installed = s.phone.running = true;
        s.phone.devices = {{"p", "Galaxy A52 5G", "smartphone", PhoneDevice::Pairing::Paired, "", true, 21, true, "5G", true, true, true, true}};
        s.drives = {{{"/v", "Stick", "/run/media/x", 64000000000, "/d", false, false}, "12 GB free of 64 GB", false}, {{"/w", longText, "", 1000, "/d", true, true}, "", true}};
        for (unsigned i = 0; i < 9; ++i) s.notes.items.push_back(note(i, i < 4 ? "Discord" : i < 7 ? "Mail" : longText, static_cast<int>(i % 4), i == 1));
        s.notes.listed = 9;
        s.notes.kept = 4;
        s.notes.muted = {"Discord"};
        s.notes.folded = {"Mail"};
        s.notes.silencedApps = {"Discord"};
    };
    // On lower screens it leaves out one thing after another.
    addHub(views, "full", full, true, {620, 700, 760, 820, 900, 980, 1060, 1380});
    addHub(views, "full, two players", [=](HubState& s) {
        full(s);
        s.media.players = {{"a", "Spotify", true}, {"b", "Zen", false}};
    }, true, {620, 700, 760, 820, 900, 980, 1060, 1380});
    addHub(views, "song with lyric", [](HubState& s) {
        s.atBottom = true;
        s.media = song(false);
        s.media.length = 300;
        s.media.canSeek = true;
        s.lyric = {true, longText, 12, 0, true};
        s.scrub = 0.4f;
        s.dnd = s.game = s.gameAuto = s.caffeine = true;
        s.system = &stats(false);
        s.backlight = false;
        s.audio = &audio(-1);
    });
    addHub(views, "history", [](HubState& s) {
        s.notes.history = true;
        s.notes.kept = 30;
        s.notes.scroll = 2;
        for (unsigned i = 0; i < 30; ++i) s.notes.items.push_back(note(i, std::format("App {}", i / 3), 2));
    });
    addHub(views, "muted apps", [](HubState& s) {
        s.notes.silenced = true;
        s.notes.silencedApps = {"Discord", longText, "Mail"};
    });
    addHub(views, "no hardware", [](HubState& s) {
        s.bluetooth = {};
        s.wifi = {};
        s.caffeineAvailable = false;
        s.tiles = {};
        s.phone.installed = true;
    });
    const auto devices = [](HubState& s) {
        s.page = 1;
        for (int i = 0; i < 14; ++i) s.bluetooth.devices.push_back({std::format("/d{}", i), i == 1 ? longText : "WH-1000XM5", i % 2 ? "audio-headset" : "input-mouse", i < 6, i < 2, i == 3, i == 0 ? 80 : -1});
        s.bluetooth.discovering = true;
        s.bluetooth.failed = "/d8";
    };
    addHub(views, "bluetooth", devices);
    addHub(views, "bluetooth off", [](HubState& s) { s.page = 1; s.bluetooth.powered = false; });
    addHub(views, "bluetooth empty", [](HubState& s) { s.page = 1; });
    using Ask = BluetoothState::Prompt::Kind;
    for (const Ask kind : {Ask::Confirm, Ask::Authorize, Ask::Show, Ask::Enter})
        addHub(views, std::format("bluetooth asks {}", static_cast<int>(kind)), [=](HubState& s) {
            devices(s);
            s.bluetooth.prompt = {kind, "/d8", "Keyboard", "123456", true, 3};
            s.bluetoothTyped = "12";
        });
    const auto networks = [](HubState& s) {
        s.page = 1;
        s.wifiPage = true;
        for (int i = 0; i < 20; ++i) s.wifi.networks.push_back({i == 1 ? longText : std::format("Net {}", i), 100 - i * 5, i % 3 == 0 ? WifiState::Security::Open : i % 7 == 1 ? WifiState::Security::Enterprise : WifiState::Security::Password, i < 3, false, i == 2});
        s.links.links = {{"e", "enp3s0", false, true, false, true, "1 Gb/s", ""}, {"v", "Work", true, false, true, true, "WireGuard", ""}, {"u", "Broken", true, false, false, true, "OpenVPN", "No route to host"}};
    };
    addHub(views, "wifi", networks);
    addHub(views, "wifi scrolled", [=](HubState& s) { networks(s); s.wifiScroll = 5; s.wifi.scanning = true; });
    addHub(views, "wifi off", [](HubState& s) { s.page = 1; s.wifiPage = true; s.wifi.enabled = false; s.wifi.networks.clear(); });
    addHub(views, "wifi password", [=](HubState& s) {
        networks(s);
        s.prompt = {true, "Net 4", "•••••••••", 90, false, false, true};
        s.wifi.error = "Wrong password";
        s.wifi.errorSsid = "Net 4";
    });
    addHub(views, "wifi empty password", [=](HubState& s) { networks(s); s.prompt = {true, "Net 4", "", 0, true, true, false}; });
    addHub(views, "phones", [](HubState& s) {
        s.page = 1;
        s.phonePage = true;
        s.phone.installed = s.phone.running = true;
        using P = PhoneDevice::Pairing;
        s.phone.devices = {{"a", "Galaxy A52 5G", "smartphone", P::Paired, "", true, 9, false, "LTE", true, true, true, true}, {"b", "Tab", "tablet", P::Paired, "", false, -1, false, "", false, false, false, false},
                           {"c", longText, "laptop", P::Asks, "A1B2C3D4", true, -1, false, "", false, false, false, false}, {"d", "Telly", "tv", P::Asked, "A1B2C3D4", true, -1, false, "", false, false, false, false}, {"e", "New", "desktop", P::None, "", true, -1, false, "", false, false, false, false}};
        s.phoneAsked = "a";
    });
    addHub(views, "no phone", [](HubState& s) { s.page = 1; s.phonePage = true; s.phone.installed = true; });
    addHub(views, "power menu", [](HubState& s) { s.power = 1; });
    addHub(views, "moving", [](HubState& s) { s.slide = 0.4f; s.page = 0.5f; s.power = 0.3f; }, false);
}

void bars(std::vector<View>& views) {
    const std::vector<std::pair<std::string, BarOptions>> all = {
        {"quiet", {.media = false, .busy = false}}, {"busy", {}}, {"other", {.other = true}}, {"lyric in the pill", {.pillLyric = true}},
        {"clock", {.popup = "clock"}}, {"clock without a player", {.popup = "clock", .media = false}}, {"next month", {.popup = "month"}}, {"clock without weather", {.popup = "clock", .other = true}},
        {"forecast", {.popup = "forecast"}}, {"hours", {.popup = "hours"}}, {"events", {.popup = "agenda"}}, {"no events", {.popup = "agenda", .media = false, .other = true}},
        {"media", {.popup = "media"}}, {"media with little", {.popup = "media", .other = true}}, {"media with lyrics", {.popup = "media", .lyrics = true}}, {"media, first lyric", {.popup = "media", .lyrics = true, .line = 0}}, {"media, second lyric", {.popup = "media", .lyrics = true, .big = true, .line = 1}}, {"media, last lyric", {.popup = "media", .lyrics = true, .line = 23}},
        {"media, big lyrics", {.popup = "media", .lyrics = true, .big = true}},
        {"volume", {.popup = "volume"}}, {"volume with little", {.popup = "volume", .other = true}}, {"devices", {.popup = "devices"}}, {"battery", {.popup = "battery"}}, {"battery charging", {.popup = "battery", .other = true}},
        {"tray menu", {.popup = "tray"}}, {"tray menu loading", {.popup = "tray", .other = true}}, {"submenu", {.popup = "submenu"}},
    };
    for (const auto& [name, options] : all)
        for (const float width : {1264.0f, 2544.0f})
            for (const bool bottom : {false, true}) {
                BarOptions o = options;
                o.bottom = bottom;
                if (o.big && width < lyricRoomyBar) continue;
                views.push_back({std::format("bar/{} {}{}", name, width, bottom ? " bottom" : ""), width, 560, [=] { return bar(width, 560, o); }});
            }
    for (const char* popup : {"clock", "forecast", "hours", "agenda", "media", "volume", "devices", "battery", "tray", "submenu"}) {
        BarOptions o;
        o.popup = popup;
        o.lyrics = true;
        o.settle = 0.06f;
        views.push_back({std::format("bar/{} on its way", popup), 1264, 560, [=] { return bar(1264, 560, o); }, false});
    }
}

// The dock with a few apps, two of them running, one on its way out.
DockState dockState() {
    DockState s;
    s.pins = 3;
    s.apps = 5;
    const float full = 2 * dock::padding + 6 * (s.cell + dock::gap) - dock::gap + dock::separator;
    for (int i = 0; i < 5; ++i) {
        DockIcon icon{.key = std::format("app{}", i), .name = std::format("App {}", i), .icon = i == 1 ? nullptr : picture(64, 64)};
        icon.x = -full / 2 + dock::padding + static_cast<float>(i + 1) * (s.cell + dock::gap) + (i > 2 ? dock::separator : 0);
        icon.windows = static_cast<std::size_t>(i);
        icon.focused = i == 3;
        s.icons.push_back(std::move(icon));
    }
    return s;
}
DockPopup dockPopup(int cards) {
    DockPopup p{.shown = 1, .open = true, .x = 300, .name = "App 2", .nameWidth = 41.3f, .icon = picture(64, 64)};
    for (int i = 0; i < cards; ++i) p.cards.push_back({std::format("0x{}", i), i ? longText : "A window", i == 1 ? nullptr : picture(160, 100), i == 2 ? 0.7f : 1.6f});
    return p;
}

LauncherState launcher() {
    LauncherState s;
    s.present = 1;
    s.query = "fire";
    s.caretX = 30;
    using Kind = LauncherRow::Kind;
    for (int i = 0; i < 14; ++i) {
        LauncherRow row;
        row.kind = static_cast<Kind>(i % 8);
        row.section = i == 0 ? "Favorites" : i == 5 ? "Applications" : "";
        row.title = i == 2 ? longText : std::format("Result {}", i);
        row.subtitle = i == 4 ? "" : i == 3 ? longText : "Something about it";
        row.glyph = "\U000F0349";
        if (i % 3 == 0) row.icon = picture(48);
        row.favorite = i == 0;
        row.cover = i == 6;
        if (i == 7) row.swatch = theme::hex(0xff8800);
        s.rows.push_back(row);
    }
    s.selected = 2;
    s.footer = "14 results";
    return s;
}

LockState lock(bool full) {
    LockState s;
    s.measure = [](const std::string& text, const TextStyle& style) { return static_cast<float>(text.size()) * style.size * 0.5f; };
    s.present = 1;
    s.hours = "21";
    s.minutes = "48";
    s.date = "Saturday 26 December";
    s.greeting = "Good evening";
    s.user = "su0pp";
    if (full) {
        s.armed = {0, 1, 0.5f};
        s.typed = 40;
        s.capsLock = true;
        s.hasBattery = true;
        s.battery = 15;
        s.wifi = "Home";
        s.bluetooth = "WH-1000XM5";
        s.media = song();
        s.blurred = picture(64, 0, 90);
        s.tint = tint();
        for (int i = 0; i < 6; ++i) s.notes.push_back({"Discord", i == 1 ? longText : "A title", i == 2 ? "" : longText, "5m", i % 2 ? nullptr : picture(48)});
        s.weather = weather();
    }
    return s;
}

void others(std::vector<View>& views) {
    const auto add = [&](const std::string& name, float width, float height, auto layout, bool settled = true) {
        views.push_back({std::format("{} {}", name, width), width, height, [=] {
                             Interaction ui;
                             return Scene(layout(width, height, ui));
                         }, settled});
    };
    // The launcher.
    const float panelWidth = launcherPanelWidth + 2 * launcherMargin, panelHeight = launcherPanelHeight + 2 * launcherMargin;
    const auto launch = [&](const std::string& name, const std::function<void(LauncherState&)>& change, bool settled = true) {
        add("launcher/" + name, panelWidth, panelHeight, [=](float w, float h, const Interaction& ui) {
            LauncherState s = launcher();
            change(s);
            return layoutLauncher(w, h, s, ui);
        }, settled);
    };
    launch("results", [](LauncherState&) {});
    launch("nothing typed", [](LauncherState& s) { s.query.clear(); s.caretX = 0; s.footer.clear(); });
    launch("nothing found", [](LauncherState& s) { s.rows.clear(); s.empty = "Nothing found"; });
    launch("scrolled", [](LauncherState& s) { s.scroll = 200; s.selectFromX = 0; s.selectToX = 30; s.caretShown = false; });
    launch("menu", [](LauncherState& s) {
        s.menu = {{"open", "Open", "\U000F0349"}, {"hide", "Hide from the list", "\U000F0349"}, {"desk", "Add to desktop", "\U000F0349"}};
        s.menuX = 850;
        s.menuY = 540;
    });
    launch("settings", [](LauncherState& s) {
        for (std::size_t i = 0; i < s.rows.size(); ++i) {
            auto& set = s.rows[i].setting;
            set.present = true;
            set.toggle = i % 3 == 0;
            set.choice = i % 3 == 1;
            set.on = i % 2 == 0;
            set.changed = i % 4 == 0;
            set.value = set.choice ? "Celsius" : "20 s";
            set.canLower = i != 2;
            set.canRaise = i != 5;
            set.editing = i == 8;
            set.caret = i == 8;
            set.editWidth = 24;
        }
    });
    launch("clipboard text", [](LauncherState& s) { s.preview = LauncherPreview{false, longText + "\n" + longText, nullptr, false, {{"Type", "Text"}, {"Length", "200"}}}; });
    launch("clipboard picture", [](LauncherState& s) { s.preview = LauncherPreview{true, "", picture(320, 180), false, {{"Type", "Image"}, {"Size", "320 × 180"}}}; });
    launch("clipboard loading", [](LauncherState& s) { s.preview = LauncherPreview{true, "", nullptr, true, {}}; });
    launch("on its way", [](LauncherState& s) { s.present = 0.5f; }, false);

    // The lock screen and the login screen.
    for (const auto& [w, h] : {std::pair{1280.0f, 800.0f}, {1920.0f, 1080.0f}, {2560.0f, 1440.0f}}) {
        add("lock/plain", w, h, [](float width, float height, const Interaction& ui) { return layoutLock(width, height, lock(false), ui); });
        add("lock/full", w, h, [](float width, float height, const Interaction& ui) { return layoutLock(width, height, lock(true), ui); });
        add("lock/lyrics", w, h, [](float width, float height, const Interaction& ui) {
            LockState s = lock(true);
            s.lyrics = lyrics(5, true);
            s.lyricRows = lyricRows();
            s.lyricsOn = true;
            s.charging = true;
            Interaction moving = ui;
            moving.setLyrics(true);
            moving.setLyricIndex(5, 7);
            rest(moving);
            return layoutLock(width, height, s, moving);
        });
        add("lock/checking", w, h, [](float width, float height, const Interaction& ui) {
            LockState s = lock(false);
            s.status = LockState::Status::Checking;
            s.typed = 5;
            s.phase = 1.2f;
            return layoutLock(width, height, s, ui);
        });
        add("lock/wrong", w, h, [](float width, float height, const Interaction& ui) {
            LockState s = lock(false);
            s.status = LockState::Status::Wrong;
            s.shake = 6;
            s.media = song(false);
            return layoutLock(width, height, s, ui);
        });
        for (int list = 0; list < 4; ++list)
            add(std::format("greeter/{}", list), w, h, [=](float width, float height, const Interaction& ui) {
                GreeterState s;
                s.measure = lock(false).measure;
                s.present = 1;
                s.armed = {0, 0, list == 3 ? 1.0f : 0.0f};
                s.fade = list == 3 ? 0.3f : 0;
                s.backdrop = list == 3 ? nullptr : picture(160, 90);
                s.hours = "21";
                s.minutes = "48";
                s.date = "Saturday 26 December";
                s.user = list == 2 ? longText : "su0pp";
                s.placeholder = "Password";
                s.session = "Hyprland";
                s.typed = list * 6;
                s.text = list == 3 ? "secret" : "";
                s.visible = s.capsLock = s.preview = s.bad = list == 3;
                s.note = list == 3 ? "Wrong password" : "";
                s.asksName = list == 2;
                s.accountsOpen = list == 1;
                s.sessionsOpen = list == 2;
                for (int i = 0; i < 9; ++i) s.items.push_back(std::format("Item {}", i));
                s.cursor = 3;
                s.first = list == 1 ? 2 : 0;
                s.chosen = 4;
                return layoutGreeter(width, height, s, ui);
            });
    }

    // The capture overlay.
    const auto shot = [&](const std::string& name, const std::function<void(CaptureState&)>& change) {
        for (const auto& [w, h] : {std::pair{1280.0f, 800.0f}, {2560.0f, 1440.0f}})
            add("capture/" + name, w, h, [=](float width, float height, const Interaction& ui) {
                CaptureState s;
                s.present = 1;
                s.mode = "region";
                change(s);
                return layoutCapture(width, height, s, ui);
            });
    };
    const auto area = [](CaptureState& s) {
        s.hasSelection = true;
        s.selection = {200, 150, 600, 300};
        s.areaWidth = 900;
        s.areaHeight = 450;
        s.handles = true;
    };
    shot("empty", [](CaptureState& s) { s.note = "Drag to select an area"; });
    shot("region", area);
    shot("window", [=](CaptureState& s) { area(s); s.mode = "window"; s.handles = false; s.windowTitle = longText; s.delay = 5; });
    shot("marks", [=](CaptureState& s) {
        area(s);
        s.markUp = s.canRedo = s.brush = true;
        s.brushX = 300;
        s.brushY = 250;
        for (int i = 0; i < captureMarkTools; ++i) s.marks.push_back({i, i, i % 4, {{220, 170}, {260, 200}, {300, 220}}});
    });
    shot("brush", [=](CaptureState& s) { area(s); s.markUp = s.brush = true; s.markTool = CaptureMark::Blur; s.marks.push_back({CaptureMark::Pixelate, 0, 2, {{220, 170}, {300, 220}}}); });
    shot("highlight", [=](CaptureState& s) { area(s); s.markUp = true; s.markTool = CaptureMark::Highlight; });
    shot("video", [=](CaptureState& s) { area(s); s.record = s.audioMic = true; });
    shot("recording", [](CaptureState& s) { s.record = s.recording = true; s.mode = "screen"; s.copy = s.save = false; });
    shot("recent", [](CaptureState& s) {
        s.recentsOpen = true;
        for (int i = 0; i < 8; ++i) s.recents.push_back({std::format("Screenshot {}", i), i == 1 ? nullptr : picture(160, 90), i == 2});
        s.hoveredRecent = 2;
    });
    shot("no recent", [](CaptureState& s) { s.recentsOpen = true; });
    for (int i = 0; i < 4; ++i)
        add(std::format("scroll/{}", i), 1280, 800, [=](float width, float height, const Interaction& ui) {
            return layoutScroll(width, height, {{100, 100, 700, 400}, {190, 514, 520, 56}, i == 3, "Scroll the page", i == 1, 700, 2300, i != 2, i == 0}, ui);
        });

    // The overview.
    for (const int count : {0, 1, 5, 14})
        for (const auto& [w, h] : {std::pair{1280.0f, 800.0f}, {2560.0f, 1440.0f}})
            for (const bool bottom : {false, true})
                add(std::format("overview/{} windows{}", count, bottom ? " bottom" : ""), w, h, [=](float width, float height, const Interaction& ui) {
                    OverviewState s;
                    s.present = 1;
                    const OverviewGrid grid = overviewGrid(width, height, count, 60, bottom);
                    s.gridArea = grid.area;
                    s.titleHeight = grid.titleHeight;
                    s.stripY = grid.stripY;
                    for (int i = 0; i < 5; ++i) s.tiles.push_back({i ? std::format("Workspace {}", i) : "All workspaces", i == 0, i == 1, i == 2 ? 0.8f : 0, i, i == 3 ? std::vector<OverviewTile::Mini>{{0, 0, 0.5f, 1, picture(80, 50)}} : std::vector<OverviewTile::Mini>{}, 1.78f});
                    for (int i = 0; i < count; ++i) s.cards.push_back({std::format("0x{}", i), i == 2 ? longText : "Claude", "zen", grid.frame(i, 0), 1, i == 0 ? 1.0f : 0, i % 2 ? 1.6f : 0.7f, i == 3 ? nullptr : picture(160, 100), i == 1 ? nullptr : picture(32), i == 4});
                    s.query = count == 5 ? "cla" : "";
                    s.caretX = 20;
                    s.selectToX = count == 14 ? 20.0f : 0;
                    s.chip = count > 1;
                    s.monitorOnly = bottom;
                    s.empty = count ? "" : "No windows";
                    s.dragging = count == 5;
                    s.dragX = 400;
                    s.dragY = 400;
                    s.dragTitle = "Claude";
                    s.dragShot = picture(160, 100);
                    return layoutOverview(width, height, s, ui, bottom);
                });

    // The wallpaper switcher.
    for (const float w : {1280.0f, 2560.0f})
        for (const int count : {0, 1, 30})
            add(std::format("switcher/{}", count), w, switcherPanelHeight(w) + switcherMargin, [=](float width, float height, const Interaction& ui) {
                SwitcherState s;
                s.slide = 1;
                s.position = count > 1 ? 10.3f : 0;
                s.count = count;
                s.total = 30;
                s.selected = count ? static_cast<int>(s.position) : -1;
                for (int i = 0; i < count; ++i)
                    if (std::abs(i - s.selected) < 5) s.cards.push_back({i, i % 3 ? picture(320, 180) : nullptr, i == 9});
                s.name = longText;
                s.detail = "3840 × 2160";
                s.query = count == 1 ? "mountain" : "";
                s.selectToX = count == 1 ? 60.0f : 0;
                s.folder = "~/Pictures";
                if (count) s.chips = {{"all", "All monitors", true}, {"DP-1", "DP-1", false}, {"HDMI-A-1", "HDMI-A-1", false}};
                return layoutSwitcher(width, height, s, ui);
            });

    // The dock.
    const auto docked = [&](const std::string& name, const std::function<void(DockState&)>& change, bool settled = true) {
        for (const bool top : {false, true})
            add("dock/" + name + (top ? " top" : ""), 1280, 321, [=](float w, float h, const Interaction& ui) {
                DockState s = dockState();
                s.top = top;
                change(s);
                return layoutDock(w, h, s, ui).scene;
            }, settled);
    };
    docked("apps", [](DockState&) {});
    docked("on its way", [](DockState& s) { s.shown = 0.4f; s.icons[4].present = 0.5f; s.icons[4].leaving = true; s.icons[0].jump = 0.6f; s.apps = 4; }, false);
    docked("dragging", [](DockState& s) { s.held = "app1"; s.heldX = 700; });
    docked("small", [](DockState& s) { s.cell = 30; });
    docked("name", [](DockState& s) { s.popup = dockPopup(0); });
    docked("previews", [](DockState& s) { s.popup = dockPopup(3); });
    docked("previews on their way", [](DockState& s) { s.popup = dockPopup(2); s.popup->shown = 0.6f; s.popup->open = false; });

    // The small ones.
    for (const bool bottom : {false, true}) {
        const std::string at = bottom ? " bottom" : "";
        add("song/shown" + at, songCardWidth + 2 * songSurfaceMargin, songCardHeight + 2 * songSurfaceMargin, [=](float w, float h, const Interaction& ui) {
            return layoutSong(w, h, {bottom, song(!bottom), bottom ? nullptr : picture(64, 0, 90), bottom ? std::nullopt : std::optional(tint()), 1}, ui);
        });
        add("toasts" + at, 440, 700, [=](float w, float h, const Interaction& ui) {
            return layoutToasts(w, h, {bottom, {{note(3, "Discord", 3, true), 1}, {note(5, "Mail", 1), 1}, {note(4, longText, 0), 1}}}, ui);
        });
        add("toasts moving" + at, 440, 700, [=](float w, float h, const Interaction& ui) { return layoutToasts(w, h, {bottom, {{note(3, "Discord", 3, true), 0.4f}}}, ui); }, false);
        for (const float shape : {0.0f, 0.5f, 1.0f})
            add(std::format("osd/{}{}", shape, at), osdSurfaceWidth, osdSurfaceHeight, [=](float w, float h, const Interaction& ui) {
                return layoutOsd(w, h, {bottom, 1, shape, bottom ? 1.0f : 0.3f, bottom, !bottom, osdCardWidthFor(120, 60), bottom ? std::optional(theme::hex(0xff8800)) : std::nullopt, "\U000F057E", "Caps Lock", bottom ? "" : "On", "30%"}, ui);
            }, shape != 0.5f);
    }
    for (int i = 0; i < 6; ++i)
        add(std::format("prompt/{}", i), 1280, 800, [=](float w, float h, const Interaction& ui) {
            PromptState s;
            s.present = 1;
            s.message = "Authentication is needed to run a program as another user";
            s.command = i == 1 ? longText : "";
            s.action = "org.freedesktop.policykit.exec";
            s.user = "su0pp";
            s.prompt = "Password";
            s.error = i == 2 ? "That was not right" : "";
            s.info = i == 3 ? "Touch the sensor" : "";
            s.text = i == 4 ? "secret" : "";
            s.icon = i == 5 ? nullptr : picture(48);
            s.messageLines = 2;
            s.commandLines = 2;
            s.typed = i * 5;
            s.canSwitch = s.capsLock = i % 2;
            s.revealed = i == 4;
            s.checking = i == 3;
            s.stopped = i == 5;
            return layoutPrompt(w, h, s, ui);
        });
    for (const auto& [x, y] : {std::pair{100.0f, 100.0f}, {1275.0f, 795.0f}})
        add(std::format("picker/{}", x), 1280, 800, [=](float w, float h, const Interaction& ui) {
            return layoutPicker(w, h, {true, x, y, 11, std::vector<theme::Color>(121, theme::hex(0x336699)), "#336699"}, ui);
        });
    for (std::size_t page = 0; page < settingsPages().size(); ++page)
        add(std::format("settings/{}", settingsPages()[page].title), 960, 640, [=](float w, float h, const Interaction& ui) {
            SettingsState s;
            s.page = static_cast<int>(page);
            s.items = settingsItems(s.page, "", nullptr, {}, "");
            s.version = "1.0";
            return layoutSettings(w, h, s, ui);
        });
}

}  // namespace

std::vector<View> allViews() {
    std::vector<View> views;
    bars(views);
    hubs(views);
    others(views);
    return views;
}

std::vector<Film> allFilms(float scale) {
    std::vector<Film> films;
    struct Opening {
        std::string name;
        BarOptions options;
        float width = 1264;
    };
    const std::vector<Opening> openings = {
        {"clock", {.popup = "clock"}}, {"month sliding", {.popup = "month"}}, {"forecast", {.popup = "forecast"}}, {"volume", {.popup = "volume"}},
        {"devices", {.popup = "devices"}}, {"battery", {.popup = "battery"}}, {"tray", {.popup = "tray"}},
        {"media", {.popup = "media"}}, {"media, bottom", {.popup = "media", .bottom = true}}, {"media with lyrics", {.popup = "media", .lyrics = true}, 2544},
        {"media with big lyrics, bottom", {.popup = "media", .bottom = true, .lyrics = true, .big = true}, 2544},
        {"from the clock to media", {.popup = "media", .from = "clock"}, 2544}, {"from the clock to media, bottom", {.popup = "media", .from = "clock", .bottom = true}, 2544},
        {"lyrics arriving", {.popup = "media", .lyricsLate = true}, 2544}, {"lyrics leaving", {.popup = "media", .lyrics = true, .lyricsLate = true}, 2544},
    };
    for (const Opening& one : openings) {
        Film film{std::format("{} at {}", one.name, scale), {}};
        for (int frame = 1; frame <= 45; ++frame) {
            BarOptions o = one.options;
            o.scale = scale;
            o.settle = (static_cast<float>(frame) - 0.5f) / 60;
            film.frames.push_back(bar(one.width, 560, o));
        }
        films.push_back(std::move(film));
    }
    // The launcher on its way in, and its list while the wheel's scrolling runs out.
    const auto launching = [&](const std::string& name, const std::function<void(LauncherState&, float)>& change) {
        Film film{std::format("{} at {}", name, scale), {}};
        for (int frame = 1; frame <= 45; ++frame) {
            LauncherState s = launcher();
            s.scale = scale;
            s.present = 1;
            change(s, 1 - std::exp(-static_cast<float>(frame) / 8));
            film.frames.push_back(layoutLauncher(launcherPanelWidth + 2 * launcherMargin, launcherPanelHeight + 2 * launcherMargin, s, Interaction{}));
        }
        films.push_back(std::move(film));
    };
    // The dock coming in with an app arriving, its previews gliding to another app, and the wallpapers.
    const auto filmed = [&](const std::string& name, const std::function<Scene(float)>& picture) {
        Film film{std::format("{} at {}", name, scale), {}};
        for (int frame = 1; frame <= 45; ++frame) film.frames.push_back(picture(1 - std::exp(-static_cast<float>(frame) / 8)));
        films.push_back(std::move(film));
    };
    filmed("dock", [&](float along) {
        DockState s = dockState();
        s.scale = scale;
        s.shown = along;
        for (DockIcon& icon : s.icons) icon.x += (1 - along) * 28;
        return layoutDock(1280, 321, s, Interaction{}).scene;
    });
    filmed("dock previews", [&](float along) {
        DockState s = dockState();
        s.scale = scale;
        s.popup = dockPopup(3);
        s.popup->shown = along;
        s.popup->x += along * 117;
        return layoutDock(1280, 321, s, Interaction{}).scene;
    });
    filmed("wallpapers", [&](float along) {
        SwitcherState s;
        s.scale = scale;
        s.slide = along;
        s.position = 3 + along;
        s.count = s.total = 9;
        for (int i = 0; i < 9; ++i) s.cards.push_back({i, picture(320, 180), i == 4});
        s.name = "A name";
        s.query = "moun";
        s.chips = {{"all", "All monitors", true}, {"DP-1", "DP-1", false}};
        return layoutSwitcher(1280, switcherPanelHeight(1280) + 2 * switcherMargin, s, Interaction{});
    });
    const auto settings = [](LauncherState& s) {
        for (LauncherRow& row : s.rows) {
            row.setting.present = true;
            row.setting.value = "20";
            row.setting.changed = true;
        }
    };
    launching("launcher", [](LauncherState& s, float along) { s.present = along; });
    launching("launcher with settings", [&](LauncherState& s, float along) { settings(s); s.present = along; });
    launching("launcher scrolling", [](LauncherState& s, float along) { s.scroll = along * 170; });
    launching("settings scrolling", [&](LauncherState& s, float along) { settings(s); s.scroll = along * 170; });
    Film film{std::format("control centre at {}", scale), {}};
    for (int frame = 1; frame <= 45; ++frame) {
        HubState s = hub();
        s.scale = scale;
        s.slide = 1 - std::exp(-static_cast<float>(frame) / 8);
        film.frames.push_back(layoutHub(hubSurfaceWidth, 1380, s, Interaction{}));
    }
    films.push_back(std::move(film));
    return films;
}
