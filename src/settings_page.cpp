#include "settings_page.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <set>

#include "renderer.hpp"
#include "settings.hpp"

namespace {

constexpr float navWide = 252, navNarrow = 72;
constexpr float narrowBelow = 840;  // the pages shrink to their icons
constexpr float headerHeight = 76;
constexpr float side = 24;          // the rows' distance from the edges
constexpr float rowMax = 820;
constexpr float headingHeight = 44;
constexpr float rowGap = 2;
constexpr float aboutLine = 17;
constexpr float arrangeHeight = 292;
constexpr float barHeight = 64;     // the apply bar at the bottom
constexpr float controlsWidth = 300;  // what a slider with its number takes at the right of a row

float clamp01(float t) { return std::clamp(t, 0.0f, 1.0f); }
TextStyle text(int weight, theme::Color color, float size = theme::textMd) { return {theme::fontText, size, weight, color}; }
TextStyle icon(theme::Color color, float size) { return {theme::fontIcon, size, 400, color, true}; }
theme::Color faded(theme::Color color, float opacity) {
    color.a *= opacity;
    return color;
}
constexpr theme::Color clear{0, 0, 0, 0};

struct Group {
    int page;
    const char* title;
    std::vector<const char*> keys;
};

enum Page { Screens, Look, BarPage, LauncherPage, Alerts, Music, PowerPage, Night, Captures, OverviewPage, CalendarPage };

// Every setting has its place here; one that was forgotten turns up at the end of the bar's page.
const std::vector<Group>& groups() {
    static const std::vector<Group> list = {
        {Look, "Colours", {"theme", "themeChroma"}},
        {Look, "Wallpaper", {"@wallpaper", "wallpaperPauseBattery", "wallpaperDecode", "wallpaperGif"}},
        {BarPage, "Bar", {"showPassiveTrayItems", "privacyPill", "volumeStep"}},
        {BarPage, "Control centre", {"hubSystem", "brightnessTogether", "driveMount", "phone"}},
        {BarPage, "Dock", {"dock", "dockPreviews"}},
        {BarPage, "Desktop", {"desktopIcons", "desktopIconSize"}},
        {LauncherPage, "Launcher", {"fileSearch", "launcherScrollSpeed", "@shortcuts"}},
        {LauncherPage, "Clipboard history", {"clipboardMaxEntries", "clipboardMaxImages", "clipboardMaxLength"}},
        {LauncherPage, "Emoji", {"emojiType", "emojiSkinTone"}},
        {Alerts, "Notifications", {"notificationSeconds", "songCard"}},
        {Alerts, "On-screen displays", {"osdVolume", "osdDevices", "osdLockKeys"}},
        {Music, "Player popup", {"mediaArtBackground"}},
        {Music, "Lyrics", {"lyricsInBar", "lyricsInPlayers", "lockLyrics", "lyricsRoman"}},
        {PowerPage, "When you are away", {"idleDim", "idleLock", "idleScreensOff", "idleScreensOffLocked", "idleSleep"}},
        {PowerPage, "Game mode", {"gameModeAuto", "gameModeNotifications"}},
        {Night, "Night mode", {"nightAuto", "nightTemperature"}},
        {Night, "Your location", {"@location", "nightLatitude", "nightLongitude"}},
        {Night, "Weather", {"weather", "weatherUnit"}},
        {Captures, "Screenshots", {"captureCopy", "captureSave", "captureDelay"}},
        {Captures, "Recording", {"captureRecorder", "captureAudioDesktop", "captureAudioMic"}},
        {Captures, "Colour picker", {"colorFormat"}},
        {CalendarPage, "Events", {"@event", "eventReminder"}},
        {CalendarPage, "Calendars", {"@calendars"}},
        {OverviewPage, "Window overview", {"overviewLive", "overviewThumbnails", "overviewMonitorOnly", "overviewCardWidth"}},
    };
    return list;
}

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// "Idle: dim after" is "Dim after" under a heading that says the rest.
std::string shortLabel(const std::string& label) {
    if (label == "Video wallpaper: decoding") return "Video decoding";
    if (label == "GIF wallpapers: player") return "GIF player";
    const std::size_t colon = label.find(": ");
    std::string out = colon == std::string::npos ? label : label.substr(colon + 2);
    if (!out.empty()) out[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(out[0])));
    return out;
}

SettingsItem heading(std::string title) {
    SettingsItem item;
    item.kind = SettingsItem::Kind::Heading;
    item.title = std::move(title);
    return item;
}

SettingsItem action(const std::string& key) {
    SettingsItem item;
    item.kind = SettingsItem::Kind::Action;
    item.key = key;
    if (key == "wallpaper") {
        item.title = "Wallpaper";
        item.about = "Pick a picture, video or GIF for each monitor";
        item.button = "Choose";
    } else if (key == "shortcuts") {
        item.title = "Launcher pages";
        item.about = "Everything the launcher does when you type a colon";
        item.button = "Show";
    } else if (key == "event") {
        item.title = "Add an event";
        item.about = "Written as you would say it: dentist tomorrow 14:30. It goes into the shell's own calendar";
        item.button = "Write";
    } else if (key == "calendars") {
        item.title = "Calendars from elsewhere";
        item.about = "Subscribe to one by its address (iCal, webcal), or show a file or folder of .ics files";
        item.button = "Manage";
    } else if (key == "location") {
        item.title = "Find a place";
        item.about = "Search for your town instead of typing coordinates. Sunrise, sunset and the weather go by it";
        item.button = "Search";
    }
    return item;
}

SettingsItem settingItem(const Settings::Def& def) {
    const Settings& settings = Settings::get();
    const double value = settings.value(def.key);
    SettingsItem item;
    item.key = def.key;
    item.title = shortLabel(def.label);
    item.about = def.desc;
    item.toggle = def.min == 0 && def.max == 1 && def.step == 1 && def.choices.empty();
    item.on = value != 0;
    item.changed = settings.isChanged(def.key);
    item.canLower = value > def.min;
    item.canRaise = value < def.max;
    item.choice = !def.choices.empty();
    if (item.choice) {
        const int at = std::clamp(static_cast<int>(value), 0, static_cast<int>(def.choices.size()) - 1);
        item.value = def.choices[static_cast<std::size_t>(at)];
        return item;
    }
    if (item.toggle) return item;
    // Coordinates want exact numbers; everything else slides.
    item.slider = def.unit != "\u00b0";
    item.fraction = static_cast<float>(std::pow((value - def.min) / (def.max - def.min), 1 / settingsCurve(def)));
    const bool tight = def.unit == "\u00d7" || def.unit == "%" || def.unit == "\u00b0";
    item.value = settings.show(def.key) + (def.unit.empty() ? "" : (tight ? "" : " ") + def.unit);
    if (value == 0 && def.key.starts_with("idle")) item.value = "Never";
    return item;
}

std::string rateText(int refresh) {
    return refresh <= 0 ? "Automatic" : std::format("{:.2f} Hz", refresh / 1000.0);
}

const char* turnNames[] = {"None", "90\u00b0", "180\u00b0", "270\u00b0", "Mirrored", "Mirrored, 90\u00b0", "Mirrored, 180\u00b0",
                           "Mirrored, 270\u00b0"};

void displayItems(std::vector<SettingsItem>& items, const Displays* displays, const std::vector<Displays::Setup>& plan,
                  const std::string& selected) {
    const auto note = [&](std::string title, std::string about) {
        SettingsItem item;
        item.kind = SettingsItem::Kind::Note;
        item.title = std::move(title);
        item.about = std::move(about);
        items.push_back(std::move(item));
    };
    if (!displays) {
        note("Not available here", "The compositor does not let programs change the monitors (wlr-output-management is missing)");
        return;
    }
    const auto setup = std::ranges::find(plan, selected, &Displays::Setup::name);
    const auto& monitors = displays->monitors();
    const auto monitor = std::ranges::find(monitors, selected, &Displays::Monitor::name);
    if (setup == plan.end() || monitor == monitors.end()) {
        note("No monitors", "The compositor has not listed any");
        return;
    }
    SettingsItem arrangement;
    arrangement.kind = SettingsItem::Kind::Arrangement;
    items.push_back(heading("Arrangement"));
    items.push_back(arrangement);

    items.push_back(heading(monitor->title == monitor->name ? monitor->name : monitor->title + "  \u00b7  " + monitor->name));
    const auto enabled = std::ranges::count_if(plan, &Displays::Setup::enabled);
    if (plan.size() > 1) {
        SettingsItem item;
        item.kind = SettingsItem::Kind::Switch;
        item.key = "on";
        item.title = "Use this monitor";
        item.toggle = true;
        item.on = setup->enabled;
        item.enabled = !setup->enabled || enabled > 1;
        item.about = item.enabled ? "" : "The only one that is on";
        items.push_back(item);
    }
    const auto choice = [&](const char* key, const char* title, std::string value, std::string about = "") {
        SettingsItem item;
        item.kind = SettingsItem::Kind::Choice;
        item.key = key;
        item.title = title;
        item.about = std::move(about);
        item.choice = true;
        item.value = std::move(value);
        // A virtual monitor lists no modes to choose from.
        item.enabled = setup->enabled && (!monitor->modes.empty() || (item.key != "size" && item.key != "rate"));
        items.push_back(std::move(item));
    };
    choice("size", "Resolution", std::format("{} \u00d7 {}", setup->width, setup->height));
    choice("rate", "Refresh rate", rateText(setup->refresh));
    choice("scale", "Scale", std::format("{}%", std::lround(setup->scale * 100)),
           std::format("The desktop is {} \u00d7 {} at this scale", setup->logicalWidth(), setup->logicalHeight()));
    choice("turn", "Rotation", turnNames[std::clamp(setup->transform, 0, 7)]);
    if (displays->remembered()) {
        items.push_back(heading("Remembered"));
        SettingsItem item;
        item.kind = SettingsItem::Kind::Action;
        item.key = "forget";
        item.title = "NewShell sets these monitors up";
        item.about = "What you kept is put back at every start. Forget it to go by the compositor's own config again";
        item.button = "Forget";
        items.push_back(item);
    }
}

}  // namespace

const std::vector<SettingsPageInfo>& settingsPages() {
    static const std::vector<SettingsPageInfo> pages = {
        {"Displays", "\U000F0379"},       {"Appearance", "\U000F03D8"},     {"Bar, dock and desktop", "\U000F1513"},
        {"Launcher", "\U000F0349"},       {"Notifications", "\U000F009A"},  {"Music and lyrics", "\U000F075A"},
        {"Power and games", "\U000F0425"}, {"Night and weather", "\U000F0594"}, {"Screenshots", "\U000F0100"},
        {"Overview", "\U000F0570"},      {"Calendar", "\U000F00ED"},
    };
    return pages;
}

std::vector<SettingsItem> settingsItems(int page, const std::string& search, const Displays* displays,
                                        const std::vector<Displays::Setup>& plan, const std::string& selected) {
    std::vector<SettingsItem> items;
    const Settings& settings = Settings::get();
    const std::string wanted = lowered(search);
    if (wanted.empty() && page == Screens) {
        displayItems(items, displays, plan, selected);
        return items;
    }
    const auto matches = [&](const std::string& words) {
        // Every word typed has to be in there somewhere.
        std::size_t from = 0;
        while (from < wanted.size()) {
            const std::size_t space = std::min(wanted.find(' ', from), wanted.size());
            if (space > from && words.find(wanted.substr(from, space - from)) == std::string::npos) return false;
            from = space + 1;
        }
        return true;
    };
    std::set<std::string> placed;
    int headed = -1;
    const auto add = [&](int at, const std::string& group, SettingsItem item) {
        if (!wanted.empty()) {
            const std::string& name = settingsPages()[static_cast<std::size_t>(at)].title;
            if (!matches(lowered(item.title + " " + item.about + " " + group + " " + name))) return;
            // A heading per page, in place of the groups.
            if (headed != at) items.push_back(heading(name));
            headed = at;
        }
        items.push_back(std::move(item));
    };
    if (!wanted.empty()) {
        SettingsItem item;
        item.kind = SettingsItem::Kind::Action;
        item.key = "displays";
        item.title = "Monitors";
        item.about = "Arrangement, resolution, refresh rate, scale and rotation";
        item.button = "Open";
        add(Screens, "displays screens", std::move(item));
    }
    for (const Group& group : groups()) {
        for (const char* key : group.keys) placed.insert(key);
        if (wanted.empty() && group.page != page) continue;
        if (wanted.empty()) items.push_back(heading(group.title));
        for (const char* key : group.keys) {
            if (key[0] == '@') add(group.page, group.title, action(key + 1));
            else if (const Settings::Def* def = settings.find(key)) add(group.page, group.title, settingItem(*def));
        }
    }
    bool other = false;
    for (const Settings::Def& def : settings.defs()) {
        if (placed.contains(def.key) || (wanted.empty() && page != BarPage)) continue;
        if (wanted.empty() && !std::exchange(other, true)) items.push_back(heading("Other"));
        add(BarPage, "Other", settingItem(def));
    }
    return items;
}

double settingsCurve(const Settings::Def& def) {
    // Where the usual value is near the start of a long range, the start gets more of the slider.
    return def.max - def.min > 6 * std::max(def.def - def.min, def.step) ? 2.0 : 1.0;
}

float settingsRowWidth(float width) {
    const float nav = width < narrowBelow ? navNarrow : navWide;
    return std::min(width - nav - 2 * side, rowMax);
}

TextStyle settingsSearchStyle() { return text(theme::weightText, theme::onSurface, 14); }
TextStyle settingsValueStyle(theme::Color color) { return text(theme::weightBold, color, theme::textMd); }

namespace {
float controlsOf(const SettingsItem& item) {
    // The reset button has its place also while there is nothing to reset, so the text never moves.
    const float reset = item.kind == SettingsItem::Kind::Setting ? 40 : 0;
    if (item.kind == SettingsItem::Kind::Note) return 0;
    if (item.kind == SettingsItem::Kind::Action) return 124;
    if (item.toggle) return 60 + reset;
    if (item.choice) return 232 + reset;
    return (item.slider ? controlsWidth : 184.0f) + reset;
}
}  // namespace

void measureSettings(std::vector<SettingsItem>& items, const Renderer& renderer, float width) {
    float top = 0;
    const TextStyle about = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
    for (std::size_t i = 0; i < items.size(); ++i) {
        SettingsItem& item = items[i];
        item.top = top;
        if (item.kind == SettingsItem::Kind::Heading) {
            item.height = headingHeight;
        } else if (item.kind == SettingsItem::Kind::Arrangement) {
            item.height = arrangeHeight;
            item.first = item.last = true;
        } else {
            const float room = width - 40 - controlsOf(item) - 16;
            item.aboutLines = item.about.empty() ? 0 : std::clamp(renderer.textLines(item.about, about, room), 1, 6);
            item.height = std::max(60.0f, 14 + 20 + (item.aboutLines ? 3 + static_cast<float>(item.aboutLines) * aboutLine : 0.0f) + 14);
            item.first = i == 0 || items[i - 1].kind == SettingsItem::Kind::Heading;
            item.last = i + 1 == items.size() || items[i + 1].kind == SettingsItem::Kind::Heading;
        }
        top += item.height + (item.kind == SettingsItem::Kind::Heading ? 0.0f : rowGap);
    }
}

SettingsScene layoutSettings(float width, float height, const SettingsState& state, const Interaction& ui) {
    SettingsScene scene;
    Layer* layer = nullptr;
    const auto shapes = [&]() -> std::vector<Shape>& { return layer ? layer->shapes : scene.shapes; };
    const auto labels = [&]() -> std::vector<Label>& { return layer ? layer->labels : scene.labels; };
    const auto shape = [&](const Rect& rect, const Radii& radii, theme::Color color) { shapes().push_back({rect, radii, color}); };
    const auto label = [&](const Rect& box, std::string words, const TextStyle& style, float opacity = 1.0f, bool left = false) {
        labels().push_back({box, std::move(words), style, opacity, left});
    };
    const auto tint = [&](const Control& control) {
        return clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control));
    };
    Rect clip{0, 0, width, height};
    const auto hit = [&](const Rect& rect, const Control& control) {
        // Only what shows takes the pointer.
        const float top = std::max(rect.y, clip.y), bottom = std::min(rect.y + rect.height, clip.y + clip.height);
        if (bottom > top) scene.hits.push_back({{rect.x, top, rect.width, bottom - top}, control});
    };
    const auto button = [&](const Rect& rect, const Radii& radii, const Control& control, theme::Color fill, theme::Color content,
                            bool enabled = true) {
        const float amount = enabled ? tint(control) : 0.0f;
        if (fill.a > 0) shape(rect, radii, theme::mix(fill, theme::Color{content.r, content.g, content.b, fill.a}, amount));
        else if (amount > 0.005f) shape(rect, radii, faded(content, amount));
        if (enabled) hit(rect, control);
    };

    shape({0, 0, width, height}, 0.0f, theme::surface);
    hit({0, 0, width, height}, {ControlKind::Panel});

    // ---- The pages ----
    const bool narrow = width < narrowBelow;
    const float nav = narrow ? navNarrow : navWide;
    shape({0, 0, nav, height}, 0.0f, theme::surfaceContainerLow);
    if (!narrow) {
        label({24, 0, nav - 40, headerHeight}, "Settings", text(theme::weightBold, theme::onSurface, 20), 1, true);
    }
    float y = narrow ? 16 : headerHeight;
    const auto& pages = settingsPages();
    for (std::size_t i = 0; i < pages.size(); ++i) {
        const bool on = !state.searching && static_cast<int>(i) == state.page;
        const Control control{ControlKind::SettingsPage, std::to_string(i)};
        const Rect row{12, y, nav - 24, 46};
        const theme::Color content = on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        button(row, on ? 23.0f : 14.0f, control, on ? theme::secondaryContainer : clear, content);
        label({row.x + 6, row.y, 36, row.height}, pages[i].glyph, icon(on ? theme::onSecondaryContainer : theme::primary, 19));
        if (!narrow)
            label({row.x + 48, row.y, row.width - 56, row.height}, pages[i].title,
                  text(on ? theme::weightBold : theme::weightText, on ? content : theme::onSurface, 14), 1, true);
        y += 50;
    }
    if (!narrow && height - y > 40)
        label({24, height - 36, nav - 40, 20}, "NewShell " + state.version, text(theme::weightText, theme::outline, theme::textSm), 1, true);

    // ---- The header: the page's name and the search ----
    const float rowWidth = settingsRowWidth(width);
    const float left = nav + std::max(side, (width - nav - rowWidth) / 2);
    const float right = left + rowWidth;
    const Rect close{right - 40, 18, 40, 40};
    const Control closeControl{ControlKind::SettingsClose};
    button(close, 20, closeControl, clear, theme::onSurface);
    label(close, "\U000F0156", icon(theme::onSurfaceVariant, 18));
    const float fieldWidth = std::min(280.0f, rowWidth * 0.42f);
    const Rect field{close.x - 12 - fieldWidth, 18, fieldWidth, 40};
    label({left + 4, 0, field.x - left - 16, headerHeight}, state.searching ? "Search" : pages[static_cast<std::size_t>(state.page)].title,
          text(theme::weightBold, theme::onSurface, 24), 1, true);
    const bool lit = state.searching || state.searchChosen;
    if (lit) {
        shape(field, 20, theme::primary);
        shape({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 18, theme::surfaceContainerHighest);
    } else {
        shape(field, 20, theme::surfaceContainerHigh);
    }
    hit(field, {ControlKind::SettingsSearch});
    label({field.x + 6, field.y, 32, field.height}, "\U000F0349", icon(lit ? theme::primary : theme::onSurfaceVariant, 17));
    const Rect typed{field.x + 42, field.y, field.width - 42 - (state.searching ? 40.0f : 12.0f), field.height};
    if (state.searching) {
        label(typed, state.search, settingsSearchStyle(), 1, true);
        const Rect cross{field.x + field.width - 36, field.y + 4, 32, 32};
        button(cross, 16, {ControlKind::SettingsClear}, clear, theme::onSurface);
        label(cross, "\U000F0156", icon(theme::onSurfaceVariant, 15));
    } else {
        label(typed, "Type to search", text(theme::weightText, theme::onSurfaceVariant, 14), 1, true);
    }
    // Where typing goes: not here while a number is being typed.
    if (lit && state.caret && state.editing.empty() && state.searchWidth < typed.width)
        shape({typed.x + (state.searching ? state.searchWidth + 1 : -2), field.y + 11, 1.5f, field.height - 22}, 0.0f, theme::primary);

    // ---- The rows ----
    const bool bar = state.planChanged || state.applying || state.failed;
    const Rect area{nav, headerHeight, width - nav, height - headerHeight - (bar ? barHeight : 0.0f)};
    scene.listClip = area;
    clip = area;
    layer = &scene.list;
    const float start = area.y - state.scroll;
    scene.contentHeight = state.items.empty() ? 0.0f : state.items.back().top + state.items.back().height + 24;
    if (state.items.empty()) {
        label({area.x, area.y + area.height / 2 - 50, area.width, 44}, "\U000F0349", icon(theme::outline, 34));
        label({area.x, area.y + area.height / 2 - 2, area.width, 22}, "No setting matches \u201c" + state.search + "\u201d",
              text(theme::weightText, theme::onSurfaceVariant));
    }
    std::optional<Rect> menuField;
    const auto smallButton = [&](const Rect& rect, const Control& control, const char* glyph, bool enabled) {
        button(rect, rect.height / 2, control, clear, theme::onSurface, enabled);
        label(rect, glyph, icon(enabled ? theme::onSurfaceVariant : theme::outlineVariant, 17));
    };
    for (const SettingsItem& item : state.items) {
        const Rect row{left, start + item.top, rowWidth, item.height};
        if (item.key == state.menuKey && item.choice && !state.menu.empty())
            menuField = Rect{row.x + row.width - 20 - 232, row.y + (row.height - 36) / 2, 232, 36};
        if (row.y + row.height < area.y || row.y > area.y + area.height) continue;
        if (item.kind == SettingsItem::Kind::Heading) {
            label({row.x + 4, row.y + 16, row.width - 8, 22}, item.title, text(theme::weightBold, theme::primary, 14), 1, true);
            continue;
        }
        const float outer = 22, inner = 5;
        const Radii radii{item.first ? outer : inner, item.first ? outer : inner, item.last ? outer : inner, item.last ? outer : inner};
        shape(row, radii, theme::surfaceContainer);

        if (item.kind == SettingsItem::Kind::Arrangement) {
            // The desktop, scaled so that all of it fits with room to move things about.
            float minX = 1e9f, minY = 1e9f, maxX = -1e9f, maxY = -1e9f, wide = 0, tall = 0;
            for (const Displays::Setup& setup : state.plan) {
                if (!setup.enabled) continue;
                const auto x = static_cast<float>(setup.x), top = static_cast<float>(setup.y);
                const auto w = static_cast<float>(setup.logicalWidth()), h = static_cast<float>(setup.logicalHeight());
                minX = std::min(minX, x), minY = std::min(minY, top), maxX = std::max(maxX, x + w), maxY = std::max(maxY, top + h);
                wide = std::max(wide, w), tall = std::max(tall, h);
            }
            float offParts = 0;
            for (const Displays::Setup& setup : state.plan) offParts += setup.enabled ? 0.0f : 1.0f;
            const Rect canvas{row.x + 16, row.y + 16, row.width - 32, row.height - 32 - (offParts > 0 ? 44.0f : 0.0f)};
            const bool alone = std::ranges::count_if(state.plan, &Displays::Setup::enabled) <= 1;
            const float spare = alone ? 0.35f : 0.18f;
            const float scale = std::min(canvas.width / ((maxX - minX) + wide * spare * 2), canvas.height / ((maxY - minY) + tall * spare * 2));
            scene.arrangeScale = scale;
            const float originX = canvas.x + (canvas.width - (maxX - minX) * scale) / 2 - minX * scale;
            const float originY = canvas.y + (canvas.height - (maxY - minY) * scale) / 2 - minY * scale;
            float offX = row.x + 16;
            // The one in hand is drawn last, over the others.
            for (int pass = 0; pass < 2; ++pass) {
                for (std::size_t i = 0; i < state.plan.size(); ++i) {
                    const Displays::Setup& setup = state.plan[i];
                    const bool moving = setup.name == state.moving;
                    if (moving != (pass == 1)) continue;
                    const bool chosen = setup.name == state.selected;
                    const Control control{ControlKind::DisplayTile, setup.name};
                    if (!setup.enabled) {
                        const Rect chip{offX, row.y + row.height - 16 - 36, 168, 36};
                        offX += 176;
                        button(chip, 18, control, chosen ? theme::secondaryContainer : theme::surfaceContainerHighest,
                               chosen ? theme::onSecondaryContainer : theme::onSurface);
                        label({chip.x + 8, chip.y, 28, chip.height}, "\U000F0D90", icon(theme::onSurfaceVariant, 16));
                        label({chip.x + 40, chip.y, chip.width - 48, chip.height}, setup.name + " is off",
                              text(theme::weightText, chosen ? theme::onSecondaryContainer : theme::onSurfaceVariant), 1, true);
                        continue;
                    }
                    Rect tile{originX + static_cast<float>(setup.x) * scale + 1.5f, originY + static_cast<float>(setup.y) * scale + 1.5f,
                              static_cast<float>(setup.logicalWidth()) * scale - 3, static_cast<float>(setup.logicalHeight()) * scale - 3};
                    if (moving) {
                        layer = &scene.top;
                        tile.x += state.moveX;
                        tile.y += state.moveY;
                    }
                    const float radius = std::min(14.0f, std::min(tile.width, tile.height) / 5);
                    const theme::Color fill = chosen ? theme::primaryContainer : theme::surfaceContainerHighest;
                    const theme::Color content = chosen ? theme::onPrimaryContainer : theme::onSurface;
                    if (chosen) shape({tile.x - 2, tile.y - 2, tile.width + 4, tile.height + 4}, radius + 2, theme::primary);
                    button(tile, radius, control, fill, content);
                    if (tile.width > 60 && tile.height > 40) {
                        const float mid = tile.y + tile.height / 2;
                        label({tile.x + 6, mid - 18, tile.width - 12, 20}, setup.name, text(theme::weightBold, content, 14));
                        if (tile.height > 60 && tile.width > 90)
                            label({tile.x + 6, mid + 3, tile.width - 12, 16}, std::format("{} \u00d7 {}", setup.width, setup.height),
                                  text(theme::weightText, content, theme::textSm), 0.8f);
                    }
                    layer = &scene.list;
                }
            }
            continue;
        }

        const float dim = item.enabled ? 1.0f : 0.45f;
        // A switch works from anywhere on its row.
        const Control rowControl{ControlKind::SettingsRow, item.key};
        if (item.toggle && item.enabled) button(row, radii, rowControl, clear, theme::onSurface);
        const float textWidth = row.width - 40 - controlsOf(item) - 16;
        if (item.aboutLines == 0) {
            label({row.x + 20, row.y, textWidth, row.height}, item.title, text(theme::weightText, theme::onSurface, 15), dim, true);
        } else {
            const float block = 20 + 3 + static_cast<float>(item.aboutLines) * aboutLine;
            const float top = row.y + (row.height - block) / 2;
            label({row.x + 20, top, textWidth, 20}, item.title, text(theme::weightText, theme::onSurface, 15), dim, true);
            TextStyle about = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
            about.maxLines = item.aboutLines;
            label({row.x + 20, top + 23, textWidth, static_cast<float>(item.aboutLines) * aboutLine}, item.about, about, dim, true);
        }
        if (item.kind == SettingsItem::Kind::Note) continue;

        float edge = row.x + row.width - 20;
        const float middle = row.y + row.height / 2;
        if (item.kind == SettingsItem::Kind::Action) {
            const Rect box{edge - 104, middle - 18, 104, 36};
            const Control control{ControlKind::SettingsAction, item.key};
            button(box, std::lerp(18.0f, static_cast<float>(theme::shapeSm), clamp01(ui.pressAmount(control))), control, theme::primaryContainer, theme::onPrimaryContainer);
            label(box, item.button, text(theme::weightBold, theme::onPrimaryContainer));
            continue;
        }
        if (item.toggle) {
            const Rect track{edge - 52, middle - 16, 52, 32};
            shape(track, 16, faded(item.on ? theme::primary : theme::outline, dim));
            if (!item.on) shape({track.x + 2, track.y + 2, track.width - 4, track.height - 4}, 14, theme::surfaceContainerHighest);
            const float knob = item.on ? 24.0f : 16.0f;
            const float knobX = item.on ? track.x + track.width - 4 - knob : track.x + 8;
            shape({knobX, middle - knob / 2, knob, knob}, knob / 2, faded(item.on ? theme::onPrimary : theme::outline, dim));
            if (item.on) label({knobX, middle - knob / 2, knob, knob}, theme::glyphCheck, icon(theme::primary, 13), dim);
            edge = track.x - 8;
        } else if (item.choice) {
            const Rect box{edge - 232, middle - 18, 232, 36};
            const Control control{ControlKind::SettingsChoice, item.key};
            const bool open = item.key == state.menuKey && !state.menu.empty();
            if (open) shape({box.x - 2, box.y - 2, box.width + 4, box.height + 4}, 20, theme::primary);
            button(box, 18, control, theme::surfaceContainerHighest, theme::onSurface, item.enabled);
            label({box.x + 16, box.y, box.width - 52, box.height}, item.value, settingsValueStyle(theme::onSurface), dim, true);
            label({box.x + box.width - 36, box.y, 28, box.height}, "\U000F0140", icon(theme::onSurfaceVariant, 18), dim);
            edge = box.x - 8;
        } else {
            // The number, which a click makes a field to type in.
            const bool editing = state.editing == item.key;
            const float boxWidth = item.slider ? 88 : 104;
            float boxRight = edge;
            const Control minus{ControlKind::SettingsMinus, item.key}, plus{ControlKind::SettingsPlus, item.key};
            if (!item.slider) {
                smallButton({edge - 36, middle - 18, 36, 36}, plus, "\U000F0415", item.canRaise);
                boxRight = edge - 40;
            }
            const Rect box{boxRight - boxWidth, middle - 17, boxWidth, 34};
            const Control value{ControlKind::SettingsValue, item.key};
            if (editing) shape({box.x - 2, box.y - 2, box.width + 4, box.height + 4}, 19, theme::primary);
            button(box, 17, value, theme::surfaceContainerHighest, theme::onSurface);
            label(box, editing ? state.editText : item.value, settingsValueStyle(editing || item.changed ? theme::primary : theme::onSurface));
            if (editing && state.caret)
                shape({box.x + box.width / 2 + state.editWidth / 2 + 1, box.y + 8, 1.5f, box.height - 16}, 0.0f, theme::primary);
            if (item.slider) {
                const Rect slider{edge - controlsWidth + 8, middle - 18, controlsWidth - 8 - boxWidth - 16, 36};
                const Control control{ControlKind::SettingsSlider, item.key};
                const float grab = clamp01(ui.hoverAmount(control));
                constexpr float thick = 14, handle = theme::sliderHandle, gap = 4;
                const float x = slider.x + clamp01(item.fraction) * (slider.width - handle);
                const float low = x - gap - slider.x, highX = x + handle + gap, high = slider.x + slider.width - highX;
                if (low > 1) shape({slider.x, middle - thick / 2, low, thick}, {std::min(7.0f, low / 2), 2, 2, std::min(7.0f, low / 2)}, theme::primary);
                if (high > 1) shape({highX, middle - thick / 2, high, thick}, {2, std::min(7.0f, high / 2), std::min(7.0f, high / 2), 2}, theme::secondaryContainer);
                const float tall = std::lerp(28.0f, 32.0f, grab);
                shape({x, middle - tall / 2, handle, tall}, handle / 2, theme::primary);
                hit(slider, control);
                edge = slider.x - 8;
            } else {
                smallButton({box.x - 40, middle - 18, 36, 36}, minus, "\U000F0374", item.canLower);
                edge = box.x - 48;
            }
        }
        if (item.changed) {
            const Rect undo{edge - 32, middle - 16, 32, 32};
            smallButton(undo, {ControlKind::SettingsReset, item.key}, "\U000F054D", true);
        }
    }
    layer = nullptr;
    clip = {0, 0, width, height};

    // How far down the page is.
    if (scene.contentHeight > area.height + 1) {
        const float tall = std::max(36.0f, area.height * area.height / scene.contentHeight);
        const float at = clamp01(state.scroll / (scene.contentHeight - area.height)) * (area.height - tall - 12);
        shape({width - 9, area.y + 6 + at, 4, tall}, 2, theme::outlineVariant);
    }

    // ---- The apply bar ----
    if (bar) {
        const Rect strip{nav, height - barHeight, width - nav, barHeight};
        shape(strip, 0.0f, theme::surfaceContainerHigh);
        hit(strip, {ControlKind::Panel});
        const Rect apply{right - 112, strip.y + 13, 112, 38};
        const Rect discard{apply.x - 8 - 112, strip.y + 13, 112, 38};
        const Control applyControl{ControlKind::SettingsAction, "apply"}, discardControl{ControlKind::SettingsAction, "discard"};
        label({left + 4, strip.y, discard.x - left - 16, strip.height},
              state.applying ? "Setting up the monitors\u2026"
              : state.failed ? "The compositor did not accept that setup"
                             : "You can go back if the new setup does not work",
              text(theme::weightText, state.failed ? theme::error : theme::onSurfaceVariant), 1, true);
        button(discard, 19, discardControl, clear, theme::onSurface, !state.applying);
        label(discard, "Discard", text(theme::weightBold, theme::onSurface), state.applying ? 0.45f : 1.0f);
        const bool can = state.planChanged && !state.applying;
        button(apply, 19, applyControl, can ? theme::primary : theme::surfaceContainerHighest, theme::onPrimary, can);
        label(apply, "Apply", text(theme::weightBold, can ? theme::onPrimary : theme::onSurfaceVariant));
    }

    // ---- The menu of a choice, over everything ----
    layer = &scene.top;
    if (menuField && !state.menu.empty()) {
        constexpr float entry = 38, inset = 6;
        const float full = static_cast<float>(state.menu.size()) * entry + 2 * inset;
        const float below = height - 12 - (menuField->y + menuField->height + 6), above = menuField->y - 6 - 12;
        const bool down = full <= below || below >= above;
        const float tall = std::min(full, std::max(entry + 2 * inset, down ? below : above));
        const Rect card{menuField->x, down ? menuField->y + menuField->height + 6 : menuField->y - 6 - tall, menuField->width, tall};
        scene.menuHidden = std::max(0.0f, full - tall);
        shape({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, 21, theme::outlineVariant);
        shape(card, 20, theme::surfaceContainerHigh);
        hit({0, 0, width, height}, {ControlKind::Panel, "menu"});  // a click beside it closes it
        hit(card, {ControlKind::Panel, "card"});
        const float scroll = std::clamp(state.menuScroll, 0.0f, scene.menuHidden);
        for (std::size_t i = 0; i < state.menu.size(); ++i) {
            const Rect line{card.x + inset, card.y + inset + static_cast<float>(i) * entry - scroll, card.width - 2 * inset, entry};
            // Whole entries only: this layer is not clipped.
            if (line.y < card.y + inset - 1 || line.y + line.height > card.y + card.height - inset + 1) continue;
            const Control control{ControlKind::SettingsMenuItem, std::to_string(i)};
            const bool on = static_cast<int>(i) == state.menuCurrent;
            button(line, 14, control, on ? theme::secondaryContainer : clear, on ? theme::onSecondaryContainer : theme::onSurface);
            label({line.x + 12, line.y, line.width - 48, line.height}, state.menu[i],
                  text(on ? theme::weightBold : theme::weightText, on ? theme::onSecondaryContainer : theme::onSurface), 1, true);
            if (on) label({line.x + line.width - 36, line.y, 28, line.height}, theme::glyphCheck, icon(theme::onSecondaryContainer, 15));
        }
        if (scene.menuHidden > 0) {
            const float thumb = std::max(24.0f, (tall - 24) * tall / full);
            shape({card.x + card.width - 5, card.y + 12 + (tall - 24 - thumb) * scroll / scene.menuHidden, 3, thumb}, 1.5f, theme::outline);
        }
    }

    // ---- Is the new setup all right? ----
    if (state.trialLeft) {
        shape({0, 0, width, height}, 0.0f, faded(theme::surface, 0.7f));
        hit({0, 0, width, height}, {ControlKind::Panel, "trial"});
        const float w = std::min(420.0f, width - 32);
        const Rect card{(width - w) / 2, (height - 216) / 2, w, 216};
        shape({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeXl + 1, theme::outlineVariant);
        shape(card, theme::shapeXl, theme::surfaceContainerHigh);
        label({card.x, card.y + 22, card.width, 32}, "\U000F0379", icon(theme::primary, 28));
        label({card.x + 20, card.y + 62, card.width - 40, 26}, "Keep this setup?", text(theme::weightBold, theme::onSurface, 19));
        label({card.x + 20, card.y + 94, card.width - 40, 20},
              *state.trialLeft == 1 ? "The old one comes back in 1 second" : std::format("The old one comes back in {} seconds", *state.trialLeft),
              text(theme::weightText, theme::onSurfaceVariant, 14));
        const float part = (card.width - 40 - 8) / 2;
        const Rect back{card.x + 20, card.y + card.height - 20 - 44, part, 44}, keep{back.x + part + 8, back.y, part, 44};
        const Control backControl{ControlKind::SettingsAction, "back"}, keepControl{ControlKind::SettingsAction, "keep"};
        button(back, 22, backControl, theme::surfaceContainerHighest, theme::onSurface);
        label(back, "Go back", text(theme::weightBold, theme::onSurface, 14));
        button(keep, 22, keepControl, theme::primary, theme::onPrimary);
        label(keep, "Keep it", text(theme::weightBold, theme::onPrimary, 14));
    }
    return scene;
}
