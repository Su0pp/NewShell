#include "launcher.hpp"
#include "settings.hpp"
#include "sun.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <wayland-egl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <cctype>
#include <format>
#include <nlohmann/json.hpp>
#include <stdexcept>

#include "app.hpp"
#include "steamicons.hpp"
#include "backup.hpp"
#include "emoji.hpp"
#include "colour.hpp"
#include "system.hpp"

namespace {

using namespace std::chrono_literals;
using Json = nlohmann::json;
namespace fs = std::filesystem;

// "Search the web" goes here.
constexpr const char* searchUrl = "https://www.startpage.com/sp/search?query=";

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

std::string trimmed(const std::string& text) {
    std::size_t start = 0, end = text.size();
    while (start < end && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(start, end - start);
}

bool contains(const std::string& text, const std::string& part) { return text.find(part) != std::string::npos; }

std::string urlEncoded(const std::string& text) {
    std::string out;
    for (const unsigned char c : text) {
        if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            out += static_cast<char>(c);
        } else {
            char buffer[4];
            std::snprintf(buffer, sizeof buffer, "%%%02X", c);
            out += buffer;
        }
    }
    return out;
}

std::int64_t nowMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch()).count();
}

// "just now", "5 min ago", "3 h ago", "2 days ago" for something that happened this long ago.
std::string ago(std::int64_t milliseconds, bool known) {
    if (!known) return "";
    const std::int64_t minutes = std::max<std::int64_t>(0, milliseconds) / 60000;
    if (minutes < 1) return "just now";
    if (minutes < 60) return std::to_string(minutes) + " min ago";
    if (minutes < 60 * 24) return std::to_string(minutes / 60) + " h ago";
    const std::int64_t days = minutes / (60 * 24);
    return std::to_string(days) + (days == 1 ? " day ago" : " days ago");
}

std::string byteSize(std::int64_t bytes) {
    char buffer[32];
    if (bytes < 1024) std::snprintf(buffer, sizeof buffer, "%lld B", static_cast<long long>(bytes));
    else if (bytes < 1024 * 1024) std::snprintf(buffer, sizeof buffer, "%.1f KB", static_cast<double>(bytes) / 1024);
    else std::snprintf(buffer, sizeof buffer, "%.1f MB", static_cast<double>(bytes) / (1024 * 1024));
    return buffer;
}

// The first part of a text, cut at a character boundary.
std::string startOf(const std::string& text, std::size_t most) {
    if (text.size() <= most) return text;
    std::size_t end = most;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xC0) == 0x80) --end;
    return text.substr(0, end) + "…";
}

std::size_t characters(const std::string& text) {
    std::size_t count = 0;
    for (const unsigned char c : text) count += (c & 0xC0) != 0x80;
    return count;
}

// Glyphs of the icon font for the rows that are not apps.
constexpr const char* glyphCalculator = "\U000F00EC";
constexpr const char* glyphWeb = "\U000F059F";
constexpr const char* glyphWindow = "\U000F08C6";
constexpr const char* glyphLockClosed = "\U000F033E";
constexpr const char* glyphImageOutline = "\U000F02E9";
constexpr const char* glyphNight = "\U000F0594";
constexpr const char* glyphMuteOff = "\U000F0581";
constexpr const char* glyphPlayPause = "\U000F040E";
constexpr const char* glyphLogout = "\U000F0343";
constexpr const char* glyphRestart = "\U000F0709";
constexpr const char* glyphPower = "\U000F0425";
constexpr const char* glyphStarOutline = "\U000F04D2";
constexpr const char* glyphEyeOff = "\U000F0209";
constexpr const char* glyphEye = "\U000F0208";
constexpr const char* glyphReverse = "\U000F04E1";
const char* glyphCopy = "\U000F018F";
constexpr const char* glyphDelete = "\U000F01B4";
constexpr const char* glyphDeleteAll = "\U000F05E9";

}  // namespace

// ---- What it remembers ----------------------------------------------------------------

LauncherPrefs::LauncherPrefs() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    file_ = (state && *state ? std::string(state) : std::string(home ? home : "") + "/.local/state") +
            "/newshell/launcher.json";
    read();
}

void LauncherPrefs::reload() {
    favorites_.clear();
    hidden_.clear();
    usage_.clear();
    answers_.clear();
    emoji_.clear();
    colours_.clear();
    read();
}

void LauncherPrefs::read() {
    std::ifstream in(file_);
    if (!in) return;
    try {
        const Json json = Json::parse(in);
        const auto list = [&](const char* key, std::vector<std::string>& out) {
            if (!json.contains(key) || !json.at(key).is_array()) return;
            for (const Json& item : json.at(key)) {
                if (item.is_string() && out.size() < 500) out.push_back(item.get<std::string>());
            }
        };
        list("favorites", favorites_);
        list("hidden", hidden_);
        list("emoji", emoji_);
        list("colours", colours_);
        if (colours_.size() > 24) colours_.resize(24);
        if (emoji_.size() > 24) emoji_.resize(24);
        if (json.contains("calc") && json.at("calc").is_array()) {
            for (const Json& item : json.at("calc")) {
                if (!item.is_object() || answers_.size() >= 30) continue;
                answers_.push_back({item.value("expr", std::string{}), item.value("text", std::string{}), item.value("t", std::int64_t{0})});
            }
        }
        if (json.contains("usage") && json.at("usage").is_object()) {
            for (const auto& [id, value] : json.at("usage").items()) {
                if (!value.is_object() || usage_.size() >= 2000) continue;
                usage_[id] = {value.value("count", 0), value.value("last", std::int64_t{0})};
            }
        }
    } catch (const std::exception&) {
        // A damaged file starts over, as if there were none.
    }
}

void LauncherPrefs::save() const {
    Json json;
    json["favorites"] = favorites_;
    json["hidden"] = hidden_;
    Json usage = Json::object();
    for (const auto& [id, use] : usage_) usage[id] = {{"count", use.count}, {"last", use.last}};
    json["usage"] = usage;
    Json calc = Json::array();
    for (const Answer& answer : answers_) calc.push_back({{"expr", answer.expression}, {"text", answer.text}, {"t", answer.when}});
    json["calc"] = calc;
    json["emoji"] = emoji_;
    json["colours"] = colours_;
    std::error_code error;
    fs::create_directories(fs::path(file_).parent_path(), error);
    const std::string temporary = file_ + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return;
        out << json.dump(1) << '\n';
    }
    fs::rename(temporary, file_, error);
}

void LauncherPrefs::addAnswer(const std::string& expression, const std::string& text) {
    std::erase_if(answers_, [&](const Answer& a) { return a.expression == expression; });
    const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch());
    answers_.insert(answers_.begin(), {expression, text, now.count()});
    if (answers_.size() > 30) answers_.resize(30);
    save();
}

void LauncherPrefs::recordEmoji(const std::string& text) {
    std::erase(emoji_, text);
    emoji_.insert(emoji_.begin(), text);
    if (emoji_.size() > 24) emoji_.resize(24);
    save();
}

void LauncherPrefs::recordColour(const std::string& hex) {
    std::erase(colours_, hex);
    colours_.insert(colours_.begin(), hex);
    if (colours_.size() > 24) colours_.resize(24);
    save();
}

void LauncherPrefs::clearAnswers() {
    answers_.clear();
    save();
}

bool LauncherPrefs::favorite(const std::string& id) const {
    return std::ranges::find(favorites_, id) != favorites_.end();
}

bool LauncherPrefs::hidden(const std::string& id) const {
    return std::ranges::find(hidden_, id) != hidden_.end();
}

void LauncherPrefs::toggleFavorite(const std::string& id) {
    if (favorite(id)) {
        std::erase(favorites_, id);
    } else {
        favorites_.push_back(id);
    }
    save();
}

void LauncherPrefs::setHidden(const std::string& id, bool hide) {
    std::erase(hidden_, id);
    if (hide) {
        hidden_.push_back(id);
        std::erase(favorites_, id);
    }
    save();
}

void LauncherPrefs::recordLaunch(const std::string& id) {
    Use& use = usage_[id];
    ++use.count;
    use.last = nowMilliseconds();
    save();
}

double LauncherPrefs::frecency(const std::string& id) const {
    const auto found = usage_.find(id);
    if (found == usage_.end()) return 0;
    const double days = static_cast<double>(nowMilliseconds() - found->second.last) / 86400000.0;
    return found->second.count * std::pow(0.5, days / 30.0);
}

// ---- The launcher ---------------------------------------------------------------------

Launcher::Launcher(App& app, wl_output* output, std::string outputName, std::string startQuery)
    : app_(app), outputName_(std::move(outputName)), query_(std::move(startQuery)), anchor_(query_.size()), caret_(query_.size()) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        .preferred_buffer_scale = onPreferredBufferScale,
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure = onConfigure,
        .closed = onClosed,
    };
    static const wp_fractional_scale_v1_listener fractionalListener = {
        .preferred_scale = onFractionalScale,
    };

    apps_ = scanApplications();
    app_.files().forget();
    rebuild();

    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(
                app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }

    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(
        app_.layerShell(), surface_, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-launcher");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    // No anchors: the compositor puts the surface in the middle of the monitor.
    zwlr_layer_surface_v1_set_size(layerSurface_,
                                   static_cast<std::uint32_t>(launcherPanelWidth + 2 * launcherMargin),
                                   static_cast<std::uint32_t>(launcherPanelHeight + 2 * launcherMargin));
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    slide_.setTarget(1.0f);
    wl_surface_commit(surface_);
}

Launcher::~Launcher() {
    if (grab_) hyprland_focus_grab_v1_destroy(grab_);
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Launcher::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Launcher::close() {
    if (!open_) return;
    open_ = false;
    closeMenu();
    slide_.setTarget(0.0f);
    if (grab_) {
        hyprland_focus_grab_v1_destroy(grab_);
        grab_ = nullptr;
    }
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    requestRedraw();
}

void Launcher::dismiss() {
    if (!open_) return;
    if (editRow_ >= 0) {
        cancelEdit();
        requestRedraw();
        return;
    }
    if (menuRow_ >= 0) {
        closeMenu();
        requestRedraw();
        return;
    }
    close();
}

// ---- What the list holds --------------------------------------------------------------

// 0 = starts with the query, 1 = a word of the name starts with it, 2 = the name contains it,
// 3 = the generic name, a keyword or the comment does; -1 = no match.
int Launcher::score(const DesktopApp& app, const std::string& query) const {
    const std::string name = lowered(app.name);
    if (name.starts_with(query)) return 0;
    if (contains(name, " " + query) || contains(name, "-" + query)) return 1;
    if (contains(name, query)) return 2;
    const std::string rest = lowered(app.genericName + " " + app.comment + " " + app.keywords);
    return contains(rest, query) ? 3 : -1;
}

std::vector<Launcher::Action> Launcher::actions() const {
    const bool dnd = app_.dnd();
    const bool night = app_.night().on();
    const AudioDevice* output = app_.audio().state().output();
    const bool muted = output && output->muted;
    Media* media = app_.media();
    const bool playing = media && media->playing();
    std::vector<Action> all = {
        {"lock", "Lock screen", "lock screen", glyphLockClosed, false},
        {"overview", "Window overview", "overview windows workspaces expose mission control", glyphWindow, false},
        {"screenshot", "Take a screenshot", "screenshot screen capture snip region window print", "\U000F0100", false},
        app_.recording() ? Action{"stoprecord", "Stop recording", "stop recording screen record video", "\U000F04DB", false}
                         : Action{"record", "Record the screen", "record screen recording video capture screencast", "\U000F044A", false},
        {"clipboard", "Clipboard history", "clipboard history copied paste", glyphCopy, false},
        {"settings", "Settings", "settings window preferences options monitors displays resolution", "\U000F0493", false},
        {"wallpaper", "Change wallpaper", "wallpaper background switcher", glyphImageOutline, false},
        {"night", night ? "Turn night mode off" : "Turn night mode on", "night mode blue light warm", glyphNight, false},
        {"dnd", dnd ? "Turn do not disturb off" : "Turn do not disturb on",
         "do not disturb dnd notifications silent mute", "\U000F009B", false},
        {"mute", muted ? "Unmute volume" : "Mute volume", "mute unmute volume sound audio", glyphMuteOff, false},
        {"playpause", playing ? "Pause music" : "Play music", "play pause music media toggle", glyphPlayPause, false},
        {"logout", "Log out", "log out logout sign exit session", glyphLogout, true},
        {"reboot", "Restart the computer", "reboot restart computer", glyphRestart, true},
        {"poweroff", "Shut down", "shut down shutdown power off poweroff turn off", glyphPower, true},
    };
    if (const Phone* phone = app_.phone()) {
        for (const PhoneDevice& device : phone->state().devices) {
            if (!device.connected()) continue;
            if (device.rings) all.push_back({"phone:ring:" + device.id, "Ring " + device.name, "ring find my phone", "\U000F009E", false});
            if (device.takesFiles) all.push_back({"phone:files:" + device.id, "Send files to " + device.name, "send share files phone", "\U000F0552", false});
            if (device.takesClipboard) all.push_back({"phone:clipboard:" + device.id, "Send the clipboard to " + device.name, "send copy phone paste", "\U000F014C", false});
        }
    }
    return all;
}

void Launcher::rank(const std::string& query) {
    rows_.clear();
    footer_.clear();
    empty_.clear();

    const auto appRow = [&](int index, const std::string& section) {
        const DesktopApp& app = apps_[static_cast<std::size_t>(index)];
        Row row;
        row.what = Row::Do::App;
        row.app = index;
        row.view.kind = LauncherRow::Kind::App;
        row.view.section = section;
        row.view.title = app.name;
        row.view.subtitle = !app.genericName.empty() ? app.genericName : app.comment;
        row.view.favorite = prefs_.favorite(app.id);
        rows_.push_back(std::move(row));
    };
    const auto byName = [&](int a, int b) {
        return lowered(apps_[static_cast<std::size_t>(a)].name) < lowered(apps_[static_cast<std::size_t>(b)].name);
    };

    // ":shortcuts": the pages. `fill` is what Enter puts in the search box.
    struct PageInfo {
        std::string command, description, fill;
    };
    static const std::vector<PageInfo> pages = {
        {":backup", "Save your setup to a file, or put a saved one back (settings, favourites, muted apps, wallpapers)", ":backup "},
        {":calc", "The calculator's recent answers (also :history)", ":calc "},
        {":calendars", "Calendars to show: subscribe to one by its address, or add an .ics file or folder", ":calendars "},
        {":clip", "Clipboard history: text after it filters; Enter copies the entry again", ":clip "},
        {":colors", "Pick a colour from the screen, or copy an earlier one; :colors #7aa2f7 writes it in the other formats", ":colors "},
        {":emoji", "Emoji and symbols: text after it searches by name; Enter copies one (also :symbols for symbols alone)", ":emoji "},
        {":event dentist tomorrow 14:30", "Adds an event to the calendar (also :add); without words it lists what is coming up", ":event "},
        {":files report", "Files and folders in your home folder, by any part of their names. Enter opens one, Ctrl+Enter its folder", ":files "},
        {":fill pattern", "Words that fit blanks, like :fill ra__g_r (_ or ? is a blank)", ":fill "},
        {":hidden", "Hidden apps: text after it filters; right-click an app to unhide it", ":hidden "},
        {":location Helsinki", "Where you are, for night mode and the weather: a town, or latitude and longitude (north and east are positive)", ":location "},
        {":reverse text", "The text backwards (also :rev); :reverse each turns every word", ":reverse "},
        {":settings", "Shell settings: text after it filters them; \u2190 \u2192 change the selected one", ":settings "},
        {":shortcuts", "This list (also :pages, :help)", ":shortcuts "},
        {":un letters", "Words made from letters, like :un tseta (? is a blank tile)", ":un "},
    };
    const auto isPage = [&](std::initializer_list<const char*> names) {
        for (const char* name : names) {
            const std::string page = name;
            if (query == page || query.starts_with(page + " ")) return true;
        }
        return false;
    };
    if (isPage({":shortcuts", ":shortcut", ":pages", ":commands", ":help"})) {
        const std::size_t space = query.find(' ');
        const std::string filter = space == std::string::npos ? "" : trimmed(query.substr(space));
        bool first = true;
        for (const auto& [command, description, fill] : pages) {
            if (!filter.empty() && !contains(lowered(command + " " + description), filter)) continue;
            Row row;
            row.what = Row::Do::Fill;
            row.text = fill;
            row.view.kind = LauncherRow::Kind::Page;
            row.view.section = first ? "Pages · Enter fills the search" : "";
            row.view.title = command;
            row.view.subtitle = description;
            row.view.glyph = ":";
            rows_.push_back(std::move(row));
            first = false;
        }
        if (rows_.empty()) empty_ = "No page matches “" + filter + "”";
        return;
    }
    // The word tools: ":un letters", ":fill pattern" and ":reverse text".
    {
        const std::size_t space = query.find(' ');
        const std::string command = query.substr(0, space);
        enum class Tool { None, Unscramble, Fill, Reverse } tool = Tool::None;
        if (command == ":un" || command == ":anagram" || command == ":word" || command == ":words" || command == ":scramble")
            tool = Tool::Unscramble;
        else if (command == ":fill" || command == ":blanks" || command == ":blank" || command == ":solve" || command == ":fillin")
            tool = Tool::Fill;
        else if (command == ":reverse" || command == ":rev" || command == ":flip" || command == ":backwards")
            tool = Tool::Reverse;
        if (tool != Tool::None) {
            // The argument keeps its case; only the reversal looks at it.
            const std::string typed = trimmed(query_);
            const std::size_t start = typed.find_first_of(" \t");
            std::string argument = start == std::string::npos ? "" : trimmed(typed.substr(start));
            const auto info = [&](const std::string& title, const std::string& subtitle) {
                Row row;
                row.what = Row::Do::None;
                row.view.kind = LauncherRow::Kind::Page;
                row.view.glyph = ":";
                row.view.title = title;
                row.view.subtitle = subtitle;
                rows_.push_back(std::move(row));
            };
            const auto result = [&](const std::string& text, const std::string& subtitle, const std::string& section,
                                    const char* glyph = "") {
                Row row;
                row.what = Row::Do::Copy;
                row.text = text;
                row.view.kind = LauncherRow::Kind::Page;
                row.view.section = section;
                row.view.title = text;
                row.view.subtitle = subtitle;
                row.view.glyph = glyph;
                rows_.push_back(std::move(row));
            };
            if (tool == Tool::Reverse) {
                if (argument.empty()) {
                    info(":reverse text", "Type the text after it, like :reverse camel. Add “each” first to turn every word on its own");
                    return;
                }
                bool each = false;
                std::string text = argument;
                if (lowered(text).starts_with("each ")) {
                    each = true;
                    text = trimmed(text.substr(5));
                }
                if (text.empty()) {
                    info(":reverse each text", "Type the text after “each”");
                    return;
                }
                if (each) {
                    result(Words::reversed(text, true), "Each word reversed · Enter to copy", "Each word reversed", glyphReverse);
                    return;
                }
                result(Words::reversed(text, false), "Reversed · Enter to copy", "Reversed", glyphReverse);
                if (text.find_first_of(" \t") != std::string::npos)
                    result(Words::reversed(text, true), "Each word reversed · Enter to copy", "Each word reversed", glyphReverse);
                return;
            }
            Words& words = app_.words();
            words.refresh();
            const bool wanted = Words::patternLength(argument) > 0;
            if (!wanted) {
                if (tool == Tool::Fill) info(":fill pattern", "Type the pattern after it, like :fill ra__g_r. _ or ? is a blank");
                else info(":un letters", "Type the letters after it, like :un tseta. ? stands for a blank tile");
                return;
            }
            if (!words.loaded()) {
                if (words.loading()) empty_ = "Reading the word list…";
                else empty_ = "No word list found. Install the words package (/usr/share/dict) or put one in ~/.local/share/newshell/words";
                return;
            }
            const auto letters = [](std::size_t n) { return std::to_string(n) + (n == 1 ? " letter" : " letters"); };
            constexpr std::size_t limit = 80;
            std::size_t shown = 0, total = 0;
            if (tool == Tool::Fill) {
                const std::vector<std::string> found = words.fit(argument, limit + 1);
                const std::size_t length = Words::patternLength(argument);
                for (std::size_t i = 0; i < found.size() && i < limit; ++i)
                    result(found[i], letters(length) + " · Enter to copy", i == 0 ? "Fits the blanks" : "");
                shown = std::min(found.size(), limit);
                total = found.size();
                if (found.size() > limit) footer_ = "Showing the first " + std::to_string(limit) + " · add letters to narrow it";
                if (rows_.empty()) empty_ = "No word fits “" + argument + "”";
            } else {
                const Words::Anagrams found = words.anagrams(argument, limit);
                const std::size_t n = Words::patternLength(argument);
                for (std::size_t i = 0; i < found.exact.size(); ++i)
                    result(found.exact[i], letters(n) + " · Enter to copy", i == 0 ? "Uses every letter" : "");
                std::size_t previous = 0;
                for (std::size_t i = 0; i < found.partial.size(); ++i) {
                    const std::size_t length = static_cast<std::size_t>(std::ranges::count_if(
                        found.partial[i], [](char c) { return (static_cast<unsigned char>(c) & 0xC0) != 0x80; }));
                    result(found.partial[i], letters(length) + " · Enter to copy",
                           length != previous || i == 0 ? (i == 0 ? "Shorter words" : "") : "");
                    previous = length;
                }
                shown = found.exact.size() + found.partial.size();
                total = found.exactTotal + found.partialTotal;
                if (total > shown) footer_ = "Showing " + std::to_string(shown) + " of " + std::to_string(total);
                if (rows_.empty()) empty_ = "No word can be made from “" + argument + "”";
            }
            return;
        }
    }
    // ":calc": the calculator's recent answers.
    if (isPage({":calc", ":calculator", ":history"})) {
        const auto now = nowMilliseconds();
        for (const LauncherPrefs::Answer& answer : prefs_.answers()) {
            Row row;
            row.what = Row::Do::Copy;
            row.text = answer.text;
            row.view.kind = LauncherRow::Kind::Page;
            row.view.glyph = "=";
            if (rows_.empty()) row.view.section = "Recent answers";
            row.view.title = answer.text;
            row.view.subtitle = answer.expression + "  ·  " + ago(now - answer.when, answer.when > 0) + "  ·  Enter to copy";
            rows_.push_back(std::move(row));
        }
        if (rows_.empty()) {
            Row row;
            row.what = Row::Do::None;
            row.view.kind = LauncherRow::Kind::Page;
            row.view.glyph = "=";
            row.view.title = "Nothing yet";
            row.view.subtitle = "Answers you copy from the calculator are kept here";
            rows_.push_back(std::move(row));
        } else {
            Row row;
            row.what = Row::Do::ClearAnswers;
            row.view.kind = LauncherRow::Kind::Page;
            row.view.glyph = glyphDeleteAll;
            row.view.title = "Clear the history";
            rows_.push_back(std::move(row));
        }
        return;
    }
    // ":event dentist tomorrow 14:30": what was understood, and Enter adds it. Below, what is coming up.
    if (isPage({":event", ":events", ":add", ":agenda", ":remind"}) && app_.agenda()) {
        Agenda& agenda = *app_.agenda();
        const std::string typed = trimmed(query_);
        const std::size_t space = typed.find(' ');
        const std::string words = space == std::string::npos ? "" : trimmed(typed.substr(space));
        const std::time_t clock = std::time(nullptr);
        const auto civil = [](std::time_t at) {
            std::tm local{};
            localtime_r(&at, &local);
            return ical::civil(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec);
        };
        const ical::Civil now = civil(clock);
        const PlannedEvent plan = planEvent(words, now);
        Row row;
        row.view.kind = LauncherRow::Kind::Page;
        row.view.glyph = "\U000F00ED";
        row.view.section = "New event";
        if (plan.title.empty()) {
            row.view.title = words.empty() ? "What, and when?" : spokenTime(plan.start, plan.end, plan.allDay, now) + ": what is it?";
            row.view.subtitle = "dentist tomorrow 14:30  \u00b7  lunch fri 12-13 @ Kampin keskus  \u00b7  gym every monday 18:00  \u00b7  trip 3.7. - 10.7.";
        } else {
            row.what = Row::Do::EventAdd;
            row.text = words;
            row.view.title = plan.title;
            row.view.subtitle = spokenTime(plan.start, plan.end, plan.allDay, now) + (plan.repeat.empty() ? "" : "  \u00b7  " + plan.repeat) +
                                (plan.place.empty() ? "" : "  \u00b7  " + plan.place) + "  \u00b7  Enter adds it";
        }
        rows_.push_back(std::move(row));
        bool first = true;
        int listed = 0;
        std::set<std::string> series;
        for (const Agenda::Entry& entry : agenda.between(clock, clock + 90 * 86400)) {
            // Something that repeats is listed once.
            if (entry.repeats && !series.insert(entry.uid + entry.title).second) continue;
            if (++listed > 40) break;
            Row next;
            next.view.kind = LauncherRow::Kind::Page;
            next.view.section = first ? "Coming up" : "";
            next.view.swatch = calendarColour(entry.source);
            next.view.title = entry.title;
            const bool own = entry.own && !entry.uid.empty();
            if (own) {
                next.what = Row::Do::EventRemove;
                next.text = entry.uid;
            }
            next.view.subtitle = own && confirm_ == "event:" + entry.uid
                                     ? (entry.repeats ? "Press Enter again to delete all of them" : "Press Enter again to delete it")
                                     : spokenTime(civil(entry.start), civil(entry.end), entry.allDay, now) + (entry.repeats ? "  \u00b7  repeats" : "") +
                                           (entry.place.empty() ? "" : "  \u00b7  " + entry.place) + "  \u00b7  " + entry.calendar;
            rows_.push_back(std::move(next));
            first = false;
        }
        footer_ = !calendarMessage_.empty() ? calendarMessage_ : "Enter twice deletes one of your own events";
        return;
    }
    // ":calendars": those that are shown; an address or a path after it adds one.
    if (isPage({":calendars", ":calendar", ":cal", ":ical"}) && app_.agenda()) {
        const std::string typed = trimmed(query_);
        const std::size_t space = typed.find(' ');
        const std::string address = space == std::string::npos ? "" : trimmed(typed.substr(space));
        Row row;
        row.view.kind = LauncherRow::Kind::Page;
        row.view.glyph = "\U000F0E17";
        row.view.section = "Add a calendar";
        if (address.empty()) {
            row.view.title = "Paste an address, or type a path";
            row.view.subtitle = "The iCal or webcal address from the calendar's settings, or an .ics file or a folder of them";
        } else {
            row.what = Row::Do::CalendarAdd;
            row.text = address;
            row.view.title = "Add this calendar";
            row.view.subtitle = address;
        }
        rows_.push_back(std::move(row));
        bool first = true;
        int number = 0;
        for (const Agenda::Source& source : app_.agenda()->sources()) {
            Row next;
            next.view.kind = LauncherRow::Kind::Page;
            next.view.section = first ? "Shown" : "";
            next.view.swatch = calendarColour(number++);
            next.view.title = source.name;
            const std::string amount = std::to_string(source.events) + (source.events == 1 ? " event" : " events");
            if (source.address.empty()) {
                next.view.subtitle = amount + "  \u00b7  what you add with :event";
            } else {
                next.what = Row::Do::CalendarRemove;
                next.text = source.address;
                // An address may hold a key to the calendar: only where it is from is shown.
                std::string from = source.address;
                if (const std::size_t scheme = from.find("//"); scheme != std::string::npos) {
                    from.erase(0, scheme + 2);
                    from.resize(std::min(from.find('/'), from.size()));
                    if (const std::size_t at = from.rfind('@'); at != std::string::npos) from.erase(0, at + 1);
                }
                next.view.subtitle = confirm_ == "calendar:" + source.address ? "Press Enter again to stop showing it"
                                     : !source.problem.empty() ? source.problem + "  \u00b7  " + from
                                     : !source.loaded ? "Fetching\u2026  \u00b7  " + from
                                                      : amount + "  \u00b7  " + from;
            }
            rows_.push_back(std::move(next));
            first = false;
        }
        footer_ = !calendarMessage_.empty() ? calendarMessage_ : "Enter twice takes a calendar away. Subscriptions are fetched every hour";
        return;
    }
    // ":location 60.17 24.94": the place sunrise and sunset are worked out for.
    if (isPage({":location", ":loc", ":place", ":sun"})) {
        Settings& settings = Settings::get();
        const std::string typed = trimmed(query_);
        const std::size_t start = typed.find_first_of(" \t");
        std::string argument = start == std::string::npos ? "" : trimmed(typed.substr(start));
        for (char& c : argument) if (c == ',' || c == ';') c = ' ';
        const auto info = [&](const std::string& title, const std::string& subtitle) {
            Row row;
            row.what = Row::Do::None;
            row.view.kind = LauncherRow::Kind::Page;
            row.view.glyph = ":";
            row.view.section = rows_.empty() ? "Location for night mode" : "";
            row.view.title = title;
            row.view.subtitle = subtitle;
            rows_.push_back(std::move(row));
        };
        char now[96];
        std::snprintf(now, sizeof now, "Now %.2f\u00b0, %.2f\u00b0", settings.nightLatitude(), settings.nightLongitude());
        double latitude = 0, longitude = 0;
        char extra = 0;
        if (argument.empty()) {
            const std::string named = app_.weather() ? app_.weather()->placeName(settings.nightLatitude(), settings.nightLongitude()) : "";
            info(":location place, or latitude longitude",
                 std::string("Type a town after it, like :location Helsinki, or the numbers, like :location 60.17 24.94. ") +
                     (named.empty() ? std::string(now) : named + ", " + (now + 4)));
        } else if (const char first = argument.front(); app_.weather() && !(std::isdigit(static_cast<unsigned char>(first)) ||
                                                                              first == '-' || first == '+' || first == '.')) {
            // A name: places that go by it, from Open-Meteo's place search.
            Weather& weather = *app_.weather();
            weather.search(argument);
            if (weather.searching()) {
                info("Looking up \u201c" + argument + "\u201d\u2026", "Places by that name, for night mode and the weather");
            } else if (weather.found().empty()) {
                info("No place called \u201c" + argument + "\u201d found", "Check the spelling or the network, or type latitude and longitude");
            } else {
                for (const Weather::Place& place : weather.found()) {
                    Row row;
                    row.what = Row::Do::Location;
                    row.text = std::format("{:.4f} {:.4f} {}", place.latitude, place.longitude, place.name);
                    row.view.kind = LauncherRow::Kind::Page;
                    row.view.glyph = ":";
                    row.view.section = rows_.empty() ? "Places \u00b7 Enter uses it for night mode and the weather" : "";
                    row.view.title = place.name;
                    std::string where = place.region;
                    if (!place.country.empty()) where += (where.empty() ? "" : ", ") + place.country;
                    row.view.subtitle = std::format("{}{}{:.2f}\u00b0, {:.2f}\u00b0", where, where.empty() ? "" : " \u00b7 ",
                                                    place.latitude, place.longitude);
                    rows_.push_back(std::move(row));
                }
            }
        } else if (std::sscanf(argument.c_str(), "%lf %lf %c", &latitude, &longitude, &extra) != 2 ||
                   latitude < -90 || latitude > 90 || longitude < -180 || longitude > 180) {
            info("Latitude and longitude, in degrees", "Like :location 60.17 24.94; latitude between -90 and 90, longitude between -180 and 180");
        } else {
            // What the sun does there today, in this machine's time.
            std::time_t midnight = std::time(nullptr);
            std::tm local{};
            localtime_r(&midnight, &local);
            local.tm_hour = local.tm_min = local.tm_sec = 0;
            local.tm_isdst = -1;
            midnight = std::mktime(&local);
            const auto start = sun::Clock::from_time_t(midnight);
            const bool nightAtStart = sun::isNight(start, latitude, longitude);
            std::string today = "The sun does not rise or set there today";
            const auto first = sun::nextChange(start, latitude, longitude);
            if (first && sun::Clock::to_time_t(*first) < midnight + 86400) {
                std::optional<sun::Clock::time_point> second = sun::nextChange(*first + std::chrono::seconds(1), latitude, longitude);
                const auto text = [](sun::Clock::time_point at) {
                    std::time_t t = sun::Clock::to_time_t(at);
                    std::tm tm{};
                    localtime_r(&t, &tm);
                    char buffer[16];
                    std::strftime(buffer, sizeof buffer, "%H:%M", &tm);
                    return std::string(buffer);
                };
                const std::string a = text(*first);
                today = "Today: " + std::string(nightAtStart ? "sunrise " : "sunset ") + a;
                if (second && sun::Clock::to_time_t(*second) < midnight + 86400)
                    today += std::string(", ") + (nightAtStart ? "sunset " : "sunrise ") + text(*second);
            }
            char title[96];
            std::snprintf(title, sizeof title, "Use %.2f\u00b0, %.2f\u00b0", latitude, longitude);
            Row row;
            row.what = Row::Do::Location;
            row.text = std::to_string(latitude) + " " + std::to_string(longitude);
            row.view.kind = LauncherRow::Kind::Page;
            row.view.glyph = ":";
            row.view.section = "Location for night mode \u00b7 Enter uses it";
            row.view.title = title;
            row.view.subtitle = today + " (this machine's time). " + now;
            rows_.push_back(std::move(row));
        }
        return;
    }
    // ":settings": the settings, with their values; text after it filters them.
    if (isPage({":settings", ":setting", ":preferences", ":prefs", ":options", ":config"})) {
        const std::size_t space = query.find(' ');
        const std::string filter = space == std::string::npos ? "" : trimmed(query.substr(space));
        const Settings& settings = Settings::get();
        for (const Settings::Def& def : settings.defs()) {
            if (!filter.empty() && !contains(lowered(def.label + " " + def.desc), filter)) continue;
            Row row;
            row.what = Row::Do::Setting;
            row.text = def.key;
            row.view.kind = LauncherRow::Kind::Page;
            row.view.glyph = "";
            if (rows_.empty()) row.view.section = "Settings";
            row.view.title = def.label;
            row.view.subtitle = def.desc;
            LauncherRow::Setting& view = row.view.setting;
            view.present = true;
            view.toggle = def.min == 0 && def.max == 1 && def.step == 1 && def.choices.empty();
            view.on = settings.value(def.key) != 0;
            view.changed = settings.isChanged(def.key);
            view.canLower = settings.value(def.key) > def.min;
            view.canRaise = settings.value(def.key) < def.max;
            view.choice = !def.choices.empty();
            if (view.choice) {
                const auto at = static_cast<std::size_t>(std::clamp(static_cast<int>(settings.value(def.key)), 0, static_cast<int>(def.choices.size()) - 1));
                view.value = def.choices[at];
                rows_.push_back(std::move(row));
                continue;
            }
            view.value = settings.show(def.key) + (def.unit.empty() ? "" : (def.unit == "×" || def.unit == "%" || def.unit == "s" || def.unit == "\u00b0" ? "" : " ") + def.unit);
            rows_.push_back(std::move(row));
        }
        if (rows_.empty()) empty_ = "No setting matches “" + filter + "”";
        else footer_ = "\u2190 \u2192 change the selected one (Shift: ten steps)  \u00b7  Enter or a click on the number types one  \u00b7  Delete resets it";
        return;
    }
    // ":colors": the picker, the colours picked before, and one typed in the other formats.
    if (isPage({":colors", ":color", ":colours", ":colour", ":pick"})) {
        const std::size_t space = query.find(' ');
        const std::string filter = space == std::string::npos ? "" : trimmed(query.substr(space));
        const int format = Settings::get().colorFormat();
        const auto add = [&](const Colour& colour, const std::string& written, const std::string& subtitle, const std::string& section) {
            Row row;
            row.what = Row::Do::Copy;
            row.text = written;
            row.view.kind = LauncherRow::Kind::Action;
            row.view.section = section;
            row.view.swatch = theme::Color{static_cast<float>(colour.r) / 255.0f, static_cast<float>(colour.g) / 255.0f, static_cast<float>(colour.b) / 255.0f, 1.0f};
            row.view.title = written;
            row.view.subtitle = subtitle;
            rows_.push_back(std::move(row));
        };
        if (!filter.empty()) {
            if (const std::optional<Colour> colour = Colour::parse(filter)) {
                add(*colour, colour->hex(), "Hex", "Enter copies");
                add(*colour, colour->rgb(), "RGB", "");
                add(*colour, colour->hsl(), "HSL", "");
            } else {
                empty_ = "Type a colour like #7aa2f7 or rgb(122, 162, 247)";
            }
            return;
        }
        Row pick;
        pick.what = Row::Do::Pick;
        pick.view.kind = LauncherRow::Kind::Action;
        pick.view.glyph = "\U000F020A";
        pick.view.title = "Pick a colour";
        pick.view.subtitle = "From anywhere on the screen";
        rows_.push_back(std::move(pick));
        for (const std::string& hex : prefs_.colours())
            if (const std::optional<Colour> colour = Colour::parse(hex))
                add(*colour, colour->written(format), format == 0 ? colour->rgb() + " \u00b7 " + colour->hsl() : colour->hex(),
                    rows_.size() == 1 ? "Picked before \u00b7 Enter copies" : "");
        return;
    }
    // ":emoji": emoji and symbols, found by name; ":symbols" only the symbols.
    if (isPage({":emoji", ":emojis", ":em", ":symbols", ":symbol", ":sym"})) {
        const std::size_t space = query.find(' ');
        const std::string command = query.substr(0, space);
        const bool symbolsOnly = command.starts_with(":sym");
        // The filter keeps its case and spaces inside: a pasted character finds itself.
        const std::string typed = trimmed(query_);
        const std::string filter = space == std::string::npos ? "" : trimmed(typed.substr(std::min(space, typed.size())));
        const int tone = Settings::get().emojiSkinTone();
        const auto add = [&](const EmojiEntry& entry, const std::string& section) {
            Row row;
            row.what = Row::Do::Emoji;
            row.text = entry.text;
            row.view.kind = LauncherRow::Kind::Emoji;
            row.view.section = section;
            row.view.glyph = emoji::withTone(entry, tone);
            std::string title = entry.name;
            if (!title.empty()) title[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(title[0])));
            row.view.title = title;
            std::string detail = emoji::groupName(entry.group);
            int shown = 0;
            for (const char* at = entry.words; *at && shown < 4; ++shown) {
                const char* end = at;
                while (*end && *end != ' ') ++end;
                detail += (shown == 0 ? " · " : ", ") + std::string(at, end);
                at = *end ? end + 1 : end;
            }
            row.view.subtitle = detail;
            rows_.push_back(std::move(row));
        };
        const std::string help = " · Enter copies";
        if (filter.empty()) {
            // The recent ones, then everything in its groups.
            for (const std::string& text : prefs_.recentEmoji()) {
                const EmojiEntry* entry = emoji::find(text);
                if (!entry || (symbolsOnly && !emoji::symbol(*entry))) continue;
                add(*entry, rows_.empty() ? "Recent" + help : "");
            }
            int group = -1;
            for (const EmojiEntry& entry : emoji::all()) {
                if (emoji::symbol(entry) != symbolsOnly) continue;
                const bool first = entry.group != group;
                group = entry.group;
                add(entry, first ? std::string(emoji::groupName(group)) + (rows_.empty() ? help : "") : "");
            }
        } else {
            for (const EmojiEntry* entry : emoji::search(filter, 300)) {
                if (symbolsOnly && !emoji::symbol(*entry)) continue;
                add(*entry, rows_.empty() ? (symbolsOnly ? "Symbols" : "Emoji and symbols") + help : "");
            }
            if (rows_.empty()) empty_ = std::string(symbolsOnly ? "No symbol" : "No emoji or symbol") + " matches “" + filter + "”";
        }
        return;
    }
    if (isPage({":clip", ":clipboard"})) {
        const std::size_t space = query.find(' ');
        const std::string filter = space == std::string::npos ? "" : trimmed(query.substr(space));
        const Clipboard& board = app_.clipboard();
        const std::vector<ClipEntry>& entries = board.entries();
        const auto now = nowMilliseconds();
        for (std::size_t i = 0; i < entries.size(); ++i) {
            const ClipEntry& entry = entries[i];
            if (!filter.empty() && !contains(entry.image ? std::string("image") : lowered(entry.text), filter)) continue;
            Row row;
            row.what = Row::Do::Clip;
            row.clip = i;
            row.clipHash = std::hash<std::string>{}((entry.image ? "i:" + entry.path : "t:" + entry.text));
            row.view.kind = LauncherRow::Kind::Clip;
            if (rows_.empty()) row.view.section = "Clipboard history · Enter copies, Delete removes";
            row.view.glyph = glyphCopy;
            std::string detail = ago(now - entry.time, entry.time > 0);
            if (entry.image) {
                row.view.title = "Image";
                row.view.cover = true;
                detail += (detail.empty() ? "" : " · ") + byteSize(entry.size);
            } else {
                std::size_t start = entry.text.find_first_not_of(" \t\r\n");
                std::string first = entry.text.substr(start == std::string::npos ? 0 : start, 200);
                if (const std::size_t end = first.find_first_of("\r\n"); end != std::string::npos) first.resize(end);
                // A cut in the middle of a character is mended.
                while (!first.empty() && (static_cast<unsigned char>(first.back()) & 0xC0) == 0x80) first.pop_back();
                row.view.title = trimmed(first);
                if (row.view.title.empty()) row.view.title = "(blank line)";
                const std::size_t lines = static_cast<std::size_t>(std::ranges::count(entry.text, '\n')) + 1;
                if (lines > 1) detail += (detail.empty() ? "" : " · ") + std::to_string(lines) + " lines";
            }
            row.view.subtitle = detail;
            rows_.push_back(std::move(row));
        }
        if (rows_.empty()) {
            if (!board.available() && board.entries().empty()) empty_ = "Clipboard history needs wl-clipboard installed";
            else empty_ = filter.empty() ? "Nothing copied yet" : "No clipboard entry matches “" + filter + "”";
        }
        return;
    }
    if (isPage({":files", ":file", ":find"})) {
        const std::string typed = trimmed(query_);
        const std::size_t space = typed.find(' ');
        const std::string text = space == std::string::npos ? "" : trimmed(typed.substr(space));
        if (text.empty()) {
            empty_ = "Type a part of a file's or folder's name";
            return;
        }
        fileRows(text, 100);
        if (rows_.empty()) empty_ = app_.files().busy() ? "Looking\u2026" : "No file or folder matches \u201c" + text + "\u201d";
        else footer_ = "Enter opens it  \u00b7  Ctrl+Enter opens its folder  \u00b7  right click for more";
        return;
    }
    if (isPage({":hidden"})) {
        const std::size_t space = query.find(' ');
        const std::string filter = space == std::string::npos ? "" : trimmed(query.substr(space));
        std::vector<int> hidden;
        for (std::size_t i = 0; i < apps_.size(); ++i) {
            if (prefs_.hidden(apps_[i].id) && (filter.empty() || score(apps_[i], filter) >= 0))
                hidden.push_back(static_cast<int>(i));
        }
        std::ranges::sort(hidden, byName);
        for (std::size_t i = 0; i < hidden.size(); ++i) appRow(hidden[i], i == 0 ? "Hidden apps" : "");
        if (rows_.empty()) empty_ = filter.empty() ? "No hidden apps" : "No hidden app matches “" + filter + "”";
        return;
    }

    if (isPage({":backup", ":backups", ":restore", ":export", ":import"})) {
        Row save;
        save.what = Row::Do::Backup;
        save.text = "save";
        save.view.kind = LauncherRow::Kind::Page;
        save.view.section = "Backup";
        save.view.title = "Save a backup now";
        save.view.subtitle = "Settings, favourites, muted apps and wallpaper choices · Enter";
        save.view.glyph = "\U000F0193";
        rows_.push_back(std::move(save));
        bool first = true;
        for (const backup::Entry& entry : backup::list()) {
            Row row;
            row.what = Row::Do::Backup;
            row.text = "restore:" + entry.path;
            row.view.kind = LauncherRow::Kind::Page;
            row.view.section = first ? "Restore one · Enter twice" : "";
            const std::time_t when = static_cast<std::time_t>(entry.time);
            std::tm local{};
            localtime_r(&when, &local);
            char stamp[64];
            std::strftime(stamp, sizeof stamp, "%-d %b %Y, %H:%M", &local);
            row.view.title = (entry.name == "newshell-before-restore.json" || entry.name == "shell-new-before-restore.json") ? std::string("Before the last restore") : std::string(stamp);
            row.view.subtitle = confirm_ == row.text ? "Press Enter again to restore; what you have now is saved first"
                                                      : entry.name + "  ·  " + std::to_string(std::max<std::uint64_t>(1, entry.size / 1024)) + " KB";
            row.view.glyph = "\U000F006F";
            rows_.push_back(std::move(row));
            first = false;
        }
        if (!backupMessage_.empty()) footer_ = backupMessage_;
        else {
            std::string where = backup::folder();
            if (const char* home = std::getenv("HOME"); home && *home && where.rfind(home, 0) == 0) where = "~" + where.substr(std::string(home).size());
            footer_ = "Backups go in " + where;
        }
        return;
    }

    std::vector<int> visible;
    for (std::size_t i = 0; i < apps_.size(); ++i) {
        if (!prefs_.hidden(apps_[i].id)) visible.push_back(static_cast<int>(i));
    }

    // The calculator's answer comes first.
    if (const std::optional<calc::Result> result = calc::evaluate(query_)) {
        Row row;
        row.what = Row::Do::Copy;
        row.text = result->text;
        row.expression = result->expression;
        row.view.kind = LauncherRow::Kind::Calc;
        row.view.title = result->text;
        row.view.subtitle = result->expression + " =  ·  Enter to copy";
        row.view.glyph = glyphCalculator;
        rows_.push_back(std::move(row));
    }

    if (query.empty()) {
        // Favourites in the order they were added, then the most used, then everything by name.
        std::vector<int> favorites, others;
        for (const std::string& id : prefs_.favorites()) {
            const auto found = std::ranges::find_if(visible, [&](int i) { return apps_[static_cast<std::size_t>(i)].id == id; });
            if (found != visible.end()) favorites.push_back(*found);
        }
        for (const int i : visible) {
            if (std::ranges::find(favorites, i) == favorites.end()) others.push_back(i);
        }
        std::vector<int> frequent;
        for (const int i : others) {
            if (prefs_.frecency(apps_[static_cast<std::size_t>(i)].id) >= 2) frequent.push_back(i);
        }
        std::ranges::sort(frequent, [&](int a, int b) {
            return prefs_.frecency(apps_[static_cast<std::size_t>(a)].id) > prefs_.frecency(apps_[static_cast<std::size_t>(b)].id);
        });
        if (frequent.size() > 5) frequent.resize(5);
        std::vector<int> rest;
        for (const int i : others) {
            if (std::ranges::find(frequent, i) == frequent.end()) rest.push_back(i);
        }
        std::ranges::sort(rest, byName);
        for (std::size_t i = 0; i < favorites.size(); ++i) appRow(favorites[i], i == 0 ? "Favorites" : "");
        for (std::size_t i = 0; i < frequent.size(); ++i) appRow(frequent[i], i == 0 ? "Frequent" : "");
        const bool headed = !favorites.empty() || !frequent.empty();
        for (std::size_t i = 0; i < rest.size(); ++i) appRow(rest[i], i == 0 && headed ? "All apps" : "");
        if (const std::size_t hidden = prefs_.hiddenApps().size(); hidden > 0)
            footer_ = std::to_string(hidden) + (hidden == 1 ? " hidden app" : " hidden apps") + " · type :hidden to manage";
        if (rows_.empty()) empty_ = "No apps found";
        return;
    }

    struct Scored {
        int app, score, favorite;
        double use;
    };
    std::vector<Scored> scored;
    for (const int i : visible) {
        const int s = score(apps_[static_cast<std::size_t>(i)], query);
        if (s >= 0)
            scored.push_back({i, s, prefs_.favorite(apps_[static_cast<std::size_t>(i)].id) ? 0 : 1,
                              prefs_.frecency(apps_[static_cast<std::size_t>(i)].id)});
    }
    // Best match first; among equals favourites, then the most used, then by name.
    std::ranges::stable_sort(scored, [&](const Scored& x, const Scored& y) {
        if (x.score != y.score) return x.score < y.score;
        if (x.favorite != y.favorite) return x.favorite < y.favorite;
        if (x.use != y.use) return x.use > y.use;
        return byName(x.app, y.app);
    });
    for (const Scored& s : scored) appRow(s.app, "");

    if (!query.starts_with(":")) {
        // Open windows whose title or app matches.
        int shown = 0;
        if (WindowManager* hyprland = app_.wm()) {
            for (const WindowManager::Client& client : hyprland->clients()) {
                if (shown >= 6) break;
                if (!contains(lowered(client.title + " " + client.appId), query)) continue;
                Row row;
                row.what = Row::Do::Window;
                row.text = client.address;
                row.view.kind = LauncherRow::Kind::Window;
                row.view.section = shown == 0 ? "Windows" : "";
                row.view.title = client.title.empty() ? client.appId : client.title;
                row.view.subtitle = "Switch to it · workspace " + client.workspace;
                row.view.glyph = glyphWindow;
                row.view.icon = app_.appIcon(client.appId, client.pid);
                rows_.push_back(std::move(row));
                ++shown;
            }
        }
        // Quick actions.
        int listed = 0;
        for (const Action& action : actions()) {
            if (listed >= 6) break;
            if (!contains(lowered(action.title + " " + action.words), query)) continue;
            Row row;
            row.what = Row::Do::Action;
            row.text = action.key;
            row.view.kind = LauncherRow::Kind::Action;
            row.view.section = listed == 0 ? "Actions" : "";
            row.view.title = action.title;
            row.view.subtitle = confirm_ == action.key ? "Press Enter again to confirm" : (action.asks ? "Asks to confirm" : "");
            row.view.glyph = action.glyph;
            rows_.push_back(std::move(row));
            ++listed;
        }
        // Files, once there is enough of a name to go by.
        if (Settings::get().fileSearch() && trimmed(query_).size() >= 3) fileRows(trimmed(query_), 5);
        // Always the last choice, and the only one when no app matches.
        Row row;
        row.what = Row::Do::Web;
        row.text = trimmed(query_);
        row.view.kind = LauncherRow::Kind::Web;
        row.view.title = "Search the web for “" + row.text + "”";
        row.view.subtitle = "Startpage · Enter to open in your browser";
        row.view.glyph = glyphWeb;
        rows_.push_back(std::move(row));
    } else if (rows_.empty()) {
        empty_ = "No apps match “" + trimmed(query_) + "”";
    }
}

namespace {

const char* fileGlyph(const std::string& path, bool folder) {
    if (folder) return "\U000F024B";
    const std::size_t dot = path.rfind('.');
    const std::string ending = dot == std::string::npos || dot < path.rfind('/') ? "" : lowered(path.substr(dot + 1));
    const auto among = [&](std::initializer_list<const char*> endings) { return std::ranges::any_of(endings, [&](const char* one) { return ending == one; }); };
    if (among({"png", "jpg", "jpeg", "webp", "gif", "svg", "avif", "heic", "bmp", "tiff", "xcf", "kra", "psd"})) return "\U000F021F";
    if (among({"mp3", "opus", "ogg", "flac", "m4a", "wav", "aac", "mid"})) return "\U000F0223";
    if (among({"mp4", "mkv", "webm", "mov", "avi", "m4v"})) return "\U000F022B";
    if (among({"pdf"})) return "\U000F0226";
    if (among({"zip", "tar", "gz", "xz", "zst", "7z", "rar", "bz2", "tgz"})) return "\U000F05C4";
    if (among({"c", "cpp", "h", "hpp", "py", "js", "ts", "rs", "go", "java", "qml", "lua", "sh", "html", "css", "json", "toml", "yaml", "yml", "xml", "kdl", "nix"})) return "\U000F022E";
    if (among({"md", "txt", "odt", "doc", "docx", "rtf", "log", "tex", "epub"})) return "\U000F0219";
    return "\U000F0214";
}

}  // namespace

void Launcher::fileRows(const std::string& text, std::size_t limit) {
    Files& files = app_.files();
    files.search(text, limit);
    const std::string wanted = Files::smallLetters(text);
    // Until the answer is there, those of the one before that still fit: the list would flicker at every letter.
    const bool before = files.busy();
    if (before && (files.searched().empty() || !wanted.starts_with(files.searched()))) return;
    const auto now = std::time(nullptr);
    bool first = true;
    std::size_t shown = 0;
    for (const Files::Found& file : files.found()) {
        if (shown >= limit) break;
        const std::size_t slash = file.path.rfind('/');
        const std::string name = file.path.substr(slash + 1);
        if (before && Files::smallLetters(name).find(wanted) == std::string::npos) continue;
        std::string folder = file.path.substr(0, slash);
        if (const char* home = std::getenv("HOME"); home && *home && (folder + "/").starts_with(std::string(home) + "/")) folder = "~" + folder.substr(std::strlen(home));
        Row row;
        row.what = Row::Do::File;
        row.text = file.path;
        row.expression = file.folder ? "folder" : "";
        row.view.kind = LauncherRow::Kind::Action;
        row.view.section = first ? "Files" : "";
        row.view.glyph = fileGlyph(file.path, file.folder);
        row.view.title = name;
        row.view.subtitle = folder;
        if (!file.folder) row.view.subtitle += "  \u00b7  " + byteSize(file.size);
        if (const std::string when = ago((static_cast<std::int64_t>(now) - file.changed) * 1000, file.changed > 0 && file.changed <= now); !when.empty()) row.view.subtitle += "  \u00b7  " + when;
        rows_.push_back(std::move(row));
        first = false;
        ++shown;
    }
}

void Launcher::filesChanged() {
    const std::string typed = lowered(trimmed(query_));
    if (typed.starts_with(":") && !typed.starts_with(":fi")) return;
    // The selection stays on what it is on; at the top it stays at the top.
    const bool top = selected_ <= 0 || selected_ >= static_cast<int>(rows_.size());
    const Row::Do what = top ? Row::Do::None : rows_[static_cast<std::size_t>(selected_)].what;
    const std::string text = top ? "" : rows_[static_cast<std::size_t>(selected_)].text;
    closeMenu();
    rebuild();
    if (!top) {
        for (std::size_t i = 0; i < rows_.size(); ++i)
            if (rows_[i].what == what && rows_[i].text == text && what != Row::Do::App) selected_ = static_cast<int>(i);
    }
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
    requestRedraw();
}

void Launcher::rebuild() {
    editRow_ = -1;
    rank(lowered(trimmed(query_)));
    selected_ = std::clamp(selected_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
}

void Launcher::setQuery(std::string query) {
    query_ = std::move(query);
    caret_ = anchor_ = query_.size();
    changed();
}

// A new search starts at the top.
void Launcher::changed() {
    backupMessage_.clear();
    closeMenu();
    selected_ = 0;
    rebuild();
    scroll_.jump(0);
    scroll_.setTarget(0);
}

float Launcher::maxScroll() const {
    std::vector<LauncherRow> views;
    views.reserve(rows_.size());
    for (const Row& row : rows_) views.push_back(row.view);
    return std::max(0.0f, launcherContentHeight(views, !footer_.empty()) - launcherListHeight);
}

void Launcher::scrollToSelection() {
    if (rows_.empty()) return;
    std::vector<LauncherRow> views;
    views.reserve(rows_.size());
    for (const Row& row : rows_) views.push_back(row.view);
    const float top = launcherRowTop(views, selected_);
    const float bottom = top + launcherRowHeightOf(views[static_cast<std::size_t>(selected_)]);
    float target = scroll_.target();
    if (top < target) target = top;
    if (bottom > target + launcherListHeight) target = bottom - launcherListHeight;
    scroll_.setTarget(std::clamp(target, 0.0f, maxScroll()));
}

void Launcher::select(int index) {
    if (rows_.empty()) return;
    selected_ = std::clamp(index, 0, static_cast<int>(rows_.size()) - 1);
    scrollToSelection();
}

std::shared_ptr<const Image> Launcher::iconOf(int app) {
    if (const auto found = icons_.find(app); found != icons_.end()) return found->second;
    const DesktopApp& entry = apps_[static_cast<std::size_t>(app)];
    std::shared_ptr<const Image> icon;
    bool settled = true;
    if (!steamGameIn(entry.exec).empty()) icon = app_.entryIcon(entry, settled);
    if (!icon && !entry.icon.empty()) icon = app_.icons().named(entry.icon);
    if (!icon) icon = app_.appIcon(entry.id);
    if (settled) icons_[app] = icon;
    return icon;
}

// ---- Doing things ---------------------------------------------------------------------

void Launcher::runAction(const std::string& key) {
    if (key == "lock") app_.lockSoon();
    else if (key == "overview") app_.defer([&app = app_] { app.openOverview(false); });
    else if (key == "screenshot") app_.defer([&app = app_] { app.openCapture(); });
    else if (key == "record") app_.defer([&app = app_] { app.openCapture(true); });
    else if (key == "stoprecord") app_.stopRecording();
    else if (key == "settings") app_.defer([&app = app_] { app.openSettings(); });
    else if (key == "wallpaper") app_.defer([&app = app_, name = outputName_] { app.openSwitcher(name); });
    else if (key == "night") app_.toggleNight();
    else if (key == "dnd") app_.setDnd(!app_.dnd());
    else if (key == "mute") app_.audio().toggleMute({AudioTarget::Kind::Output, 0});
    else if (key == "playpause") {
        if (Media* media = app_.media()) media->playPause();
    }
    else if (key.starts_with("phone:") && app_.phone()) {
        const std::string rest = key.substr(6), verb = rest.substr(0, rest.find(':')), device = rest.substr(rest.find(':') + 1);
        if (verb == "ring") app_.phone()->ring(device);
        else if (verb == "files") app_.phone()->chooseFiles(device);
        else app_.phone()->sendClipboard(device);
    }
    else if (key == "logout") sys::logout();
    else if (key == "reboot") sys::reboot();
    else if (key == "poweroff") sys::powerOff();
}

bool Launcher::onSettingsPage() const {
    const std::string typed = lowered(trimmed(query_));
    const std::string command = typed.substr(0, typed.find(' '));
    return command == ":settings" || command == ":setting" || command == ":preferences" || command == ":prefs" ||
           command == ":options" || command == ":config";
}

void Launcher::changeSetting(int index, const std::string& what, int times) {
    if (index < 0 || index >= static_cast<int>(rows_.size()) || rows_[static_cast<std::size_t>(index)].what != Row::Do::Setting) return;
    const std::string key = rows_[static_cast<std::size_t>(index)].text;
    Settings& settings = Settings::get();
    bool did = false;
    if (what == "edit") {
        const Settings::Def* def = settings.find(key);
        if (def && !def->choices.empty()) {
            if (pointer_) openChoices(index, pointer_->x - 120, pointer_->y + 14);
        } else {
            beginEdit(index);
        }
        selected_ = index;
        requestRedraw();
        return;
    }
    if (what == "minus") did = settings.nudge(key, -1, times);
    else if (what == "plus") did = settings.nudge(key, 1, times);
    else if (what == "toggle") did = settings.set(key, settings.value(key) != 0 ? 0 : 1);
    else if (what == "reset") did = settings.reset(key);
    if (did && key.starts_with("clipboard")) app_.clipboard().applyLimits();
    rebuild();
    selected_ = std::clamp(index, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
    requestRedraw();
}

void Launcher::beginEdit(int index) {
    if (index < 0 || index >= static_cast<int>(rows_.size()) || rows_[static_cast<std::size_t>(index)].what != Row::Do::Setting) return;
    editRow_ = index;
    editText_ = Settings::get().show(rows_[static_cast<std::size_t>(index)].text);
    editFresh_ = true;
    selected_ = index;
    typedAt_ = std::chrono::steady_clock::now();
}

void Launcher::commitEdit() {
    const int index = editRow_;
    editRow_ = -1;
    if (index < 0 || index >= static_cast<int>(rows_.size()) || rows_[static_cast<std::size_t>(index)].what != Row::Do::Setting) return;
    const std::string key = rows_[static_cast<std::size_t>(index)].text;
    char* end = nullptr;
    const double wanted = std::strtod(editText_.c_str(), &end);
    // Only a whole number is taken; anything else leaves the setting as it was.
    if (editText_.empty() || end == editText_.c_str() || *end != '\0') return;
    if (Settings::get().set(key, wanted) && key.starts_with("clipboard")) app_.clipboard().applyLimits();
    rebuild();
    selected_ = std::clamp(index, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
}

// Returns whether the key was used; the keys that move to another row apply the number first.
bool Launcher::typeIntoEdit(const KeyPress& press) {
    const auto accept = [&](const std::string& text) {
        if (editFresh_) {
            editText_.clear();
            editFresh_ = false;
        }
        for (const char ch : text) {
            if (editText_.size() >= 12) break;
            if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '-') editText_ += ch;
            else if (ch == ',') editText_ += '.';
        }
    };
    switch (press.kind) {
        case KeyPress::Kind::Text: accept(press.text); return true;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                std::string pasted = input->clipboardText();
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos) pasted.resize(end);
                accept(pasted);
            }
            return true;
        case KeyPress::Kind::Backspace:
            if (editFresh_) editText_.clear();
            else if (!editText_.empty()) editText_.pop_back();
            editFresh_ = false;
            return true;
        case KeyPress::Kind::SelectAll: editFresh_ = true; return true;
        case KeyPress::Kind::Enter: commitEdit(); return true;
        case KeyPress::Kind::Down:
        case KeyPress::Kind::Up:
        case KeyPress::Kind::Tab:
        case KeyPress::Kind::PageDown:
        case KeyPress::Kind::PageUp: commitEdit(); return false;
        default: return true;
    }
}

void Launcher::openChoices(int index, float x, float y) {
    if (index < 0 || index >= static_cast<int>(rows_.size()) || rows_[static_cast<std::size_t>(index)].what != Row::Do::Setting) return;
    menuRow_ = index;
    menuAt_ = {x, y};
    selected_ = index;
}

void Launcher::launch(int index) {
    if (index < 0 || index >= static_cast<int>(rows_.size())) return;
    const Row row = rows_[static_cast<std::size_t>(index)];
    switch (row.what) {
        case Row::Do::None: return;
        case Row::Do::Fill:
            setQuery(row.text);
            return;
        case Row::Do::App: {
            const DesktopApp& entry = apps_[static_cast<std::size_t>(row.app)];
            if (!launchApplication(entry)) std::fprintf(stderr, "could not start %s\n", entry.name.c_str());
            prefs_.recordLaunch(entry.id);
            break;
        }
        case Row::Do::Setting:
            // A switch flips; a number is typed; a choice opens its menu.
            if (row.view.setting.toggle) {
                changeSetting(index, "toggle");
            } else if (row.view.setting.choice) {
                float y = scene_.listClip.y - scroll_.value();
                for (int k = 0; k < index; ++k) y += launcherRowHeightOf(rows_[static_cast<std::size_t>(k)].view);
                openChoices(index, scene_.listClip.x + scene_.listClip.width - 260, y + launcherRowHeight);
            } else {
                beginEdit(index);
            }
            requestRedraw();
            return;
        case Row::Do::Location: {
            double latitude = 0, longitude = 0;
            int used = 0;
            if (std::sscanf(row.text.c_str(), "%lf %lf %n", &latitude, &longitude, &used) == 2) {
                Settings& settings = Settings::get();
                settings.set("nightLatitude", latitude);
                settings.set("nightLongitude", longitude);
                // A place picked by name keeps its name, for the weather; numbers have none.
                const std::string name = used > 0 ? row.text.substr(static_cast<std::size_t>(used)) : "";
                if (Weather* weather = app_.weather())
                    weather->setPlaceName(name, settings.nightLatitude(), settings.nightLongitude());
            }
            setQuery(":settings sunset");  // the switch and the numbers just set
            return;
        }
        case Row::Do::EventAdd: {
            const std::time_t clock = std::time(nullptr);
            std::tm local{};
            localtime_r(&clock, &local);
            const ical::Civil now = ical::civil(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec);
            const PlannedEvent plan = planEvent(row.text, now);
            const bool added = app_.agenda()->add(plan);
            setQuery(":event ");
            calendarMessage_ = added ? "Added: " + plan.title + ", " + spokenTime(plan.start, plan.end, plan.allDay, now)
                                     : "The calendar file could not be written (~/.local/share/newshell/calendar.ics)";
            rebuild();
            requestRedraw();
            return;
        }
        case Row::Do::CalendarAdd: {
            const std::string problem = app_.agenda()->subscribe(row.text);
            if (problem.empty()) setQuery(":calendars ");
            calendarMessage_ = problem;
            rebuild();
            requestRedraw();
            return;
        }
        case Row::Do::EventRemove:
        case Row::Do::CalendarRemove: {
            const bool event = row.what == Row::Do::EventRemove;
            const std::string key = (event ? "event:" : "calendar:") + row.text;
            if (confirm_ != key) {
                confirm_ = key;
                confirmAt_ = std::chrono::steady_clock::now();
            } else {
                confirm_.clear();
                if (event) app_.agenda()->remove(row.text);
                else app_.agenda()->unsubscribe(row.text);
            }
            calendarMessage_.clear();
            rebuild();
            selected_ = std::clamp(index, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
            requestRedraw();
            return;
        }
        case Row::Do::ClearAnswers:
            prefs_.clearAnswers();
            rebuild();
            selected_ = 0;
            scroll_.setTarget(0);
            requestRedraw();
            return;
        case Row::Do::Copy:
            if (row.view.kind == LauncherRow::Kind::Calc && !row.expression.empty()) prefs_.addAnswer(row.expression, row.text);
            launchCommand({"wl-copy", "--", row.text});
            break;
        case Row::Do::Clip: copyClip(row); break;
        case Row::Do::Pick: app_.defer([&app = app_] { app.openPicker(); }); break;
        case Row::Do::Emoji:
            prefs_.recordEmoji(row.text);
            launchCommand({"wl-copy", "--", row.view.glyph});  // in the chosen skin tone
            // And typed into the window that had the focus, once the launcher has given it back
            // (wtype, through the virtual keyboard protocol). Without wtype it is only copied.
            if (Settings::get().emojiType())
                launchCommand({"sh", "-c", "sleep 0.25; command -v wtype >/dev/null 2>&1 && exec wtype -- \"$1\"", "sh", row.view.glyph});
            break;
        case Row::Do::File:
            if (row.expression == "folder") app_.openFolder(row.text);
            else launchCommand({"xdg-open", row.text});
            break;
        case Row::Do::Web: launchCommand({"xdg-open", std::string(searchUrl) + urlEncoded(row.text)}); break;
        case Row::Do::Window:
            // After the launcher has gone, or the compositor hands the focus back to the old window.
            app_.defer([&app = app_, address = row.text] {
                if (WindowManager* hyprland = app.wm()) hyprland->focusClient(address);
            });
            break;
        case Row::Do::Backup: {
            const bool restoring = row.text.rfind("restore:", 0) == 0;
            // Putting a backup back replaces the current setup, so it takes a second Enter.
            if (restoring && confirm_ != row.text) {
                confirm_ = row.text;
                confirmAt_ = std::chrono::steady_clock::now();
                backupMessage_.clear();
                rebuild();
                requestRedraw();
                return;
            }
            confirm_.clear();
            if (restoring) {
                const backup::Result result = backup::load(row.text.substr(8));
                if (result.ok) app_.reloadState();  // (this starts the list afresh)
                backupMessage_ = result.message;
            } else {
                backupMessage_ = backup::save(backup::folder() + "/" + backup::newName()).message;
            }
            rebuild();
            requestRedraw();
            return;  // the page stays, with what happened in its footer
        }
        case Row::Do::Action: {
            const auto all = actions();
            const auto found = std::ranges::find_if(all, [&](const Action& a) { return a.key == row.text; });
            if (found == all.end()) return;
            if (found->key == "clipboard") {
                setQuery(":clip ");
                return;
            }
            // The dangerous ones take a second Enter.
            if (found->asks && confirm_ != found->key) {
                confirm_ = found->key;
                confirmAt_ = std::chrono::steady_clock::now();
                rebuild();
                requestRedraw();
                return;
            }
            confirm_.clear();
            runAction(row.text);
            break;
        }
    }
    close();
}

void Launcher::typed(const KeyPress& press) {
    if (!open_) return;
    // The keys choose now: only one row is lit.
    if (std::exchange(aimed_, false)) {
        ui_.hover({});
        requestRedraw();
    }
    caret_ = std::min(caret_, query_.size());
    anchor_ = std::min(anchor_, query_.size());
    typedAt_ = std::chrono::steady_clock::now();  // the cursor shows solid while typing
    blinkShown_ = true;
    const auto previous = [&](std::size_t at) {
        while (at > 0 && (static_cast<unsigned char>(query_[--at]) & 0xc0) == 0x80) {}
        return at;
    };
    const auto next = [&](std::size_t at) {
        if (at < query_.size()) ++at;
        while (at < query_.size() && (static_cast<unsigned char>(query_[at]) & 0xc0) == 0x80) ++at;
        return at;
    };
    const auto blank = [&](std::size_t at) { return query_[at] == ' '; };
    // Word by word, as in any text field: over the spaces, then over the word.
    const auto wordBefore = [&](std::size_t at) {
        while (at > 0 && blank(at - 1)) --at;
        while (at > 0 && !blank(at - 1)) --at;
        return at;
    };
    const auto wordAfter = [&](std::size_t at) {
        while (at < query_.size() && blank(at)) ++at;
        while (at < query_.size() && !blank(at)) ++at;
        return at;
    };
    if (editRow_ >= 0 && typeIntoEdit(press)) {
        requestRedraw();
        return;
    }
    const bool hasSelection = anchor_ != caret_;
    const std::size_t low = std::min(anchor_, caret_), high = std::max(anchor_, caret_);
    // Anything typed replaces what is selected.
    const auto dropSelection = [&] {
        if (anchor_ == caret_) return;
        query_.erase(low, high - low);
        caret_ = anchor_ = low;
    };
    const auto moveTo = [&](std::size_t to, bool extend) {
        caret_ = to;
        if (!extend) anchor_ = caret_;
    };
    switch (press.kind) {
        case KeyPress::Kind::Text:
            if (query_.size() - (high - low) + press.text.size() <= 200) {
                dropSelection();
                query_.insert(caret_, press.text);
                caret_ += press.text.size();
                anchor_ = caret_;
                changed();
            }
            break;
        case KeyPress::Kind::Backspace:
            if (hasSelection) {
                dropSelection();
                changed();
            } else if (caret_ > 0) {
                const std::size_t from = press.ctrl ? wordBefore(caret_) : previous(caret_);
                query_.erase(from, caret_ - from);
                caret_ = anchor_ = from;
                changed();
            }
            break;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                std::string pasted = input->clipboardText();
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos) pasted.resize(end);
                if (query_.size() - (high - low) + pasted.size() <= 200) {
                    dropSelection();
                    query_.insert(caret_, pasted);
                    caret_ += pasted.size();
                    anchor_ = caret_;
                    changed();
                }
            }
            break;
        case KeyPress::Kind::SelectAll:
            anchor_ = 0;
            caret_ = query_.size();
            break;
        case KeyPress::Kind::Copy:
        case KeyPress::Kind::Cut:
            if (hasSelection) {
                launchCommand({"wl-copy", "--", query_.substr(low, high - low)});
                if (press.kind == KeyPress::Kind::Cut) {
                    dropSelection();
                    changed();
                }
            }
            break;
        case KeyPress::Kind::Down: select(selected_ + 1); break;
        case KeyPress::Kind::Up: select(selected_ - 1); break;
        case KeyPress::Kind::Tab: select(selected_ + (press.shift ? -1 : 1)); break;
        case KeyPress::Kind::PageDown: select(selected_ + 6); break;
        case KeyPress::Kind::PageUp: select(selected_ - 6); break;
        case KeyPress::Kind::Menu:
            if (!rows_.empty()) openMenu(selected_, scene_.listClip.x + 40, scene_.listClip.y + 40);
            break;
        case KeyPress::Kind::Enter:
            if (menuRow_ >= 0) {
                closeMenu();
            } else if (press.ctrl && selected_ >= 0 && selected_ < static_cast<int>(rows_.size()) && rows_[static_cast<std::size_t>(selected_)].what == Row::Do::File) {
                menuRow_ = selected_;
                menuAct("filefolder");
            } else {
                launch(selected_);
            }
            break;
        case KeyPress::Kind::Delete:
            if (menuRow_ >= 0) break;
            if (hasSelection) {
                dropSelection();
                changed();
            } else if (onSettingsPage()) {
                changeSetting(selected_, "reset");
            } else {
                removeClip(selected_);  // only a clipboard entry goes
            }
            break;
        case KeyPress::Kind::Left:
        case KeyPress::Kind::Right: {
            if (menuRow_ >= 0) break;
            const bool right = press.kind == KeyPress::Kind::Right;
            if (onSettingsPage() && !press.ctrl) {
                // On the settings page the arrows change the setting; Ctrl moves the cursor.
                changeSetting(selected_, right ? "plus" : "minus", press.shift ? 10 : 1);
            } else if (hasSelection && !press.shift && !press.ctrl) {
                moveTo(right ? high : low, false);  // the selection folds up at its edge
            } else if (press.ctrl) {
                moveTo(right ? wordAfter(caret_) : wordBefore(caret_), press.shift);
            } else {
                moveTo(right ? next(caret_) : previous(caret_), press.shift);
            }
            break;
        }
        case KeyPress::Kind::Home: moveTo(0, press.shift); break;
        case KeyPress::Kind::End: moveTo(query_.size(), press.shift); break;
        case KeyPress::Kind::Shortcut:
        case KeyPress::Kind::Rename:
        case KeyPress::Kind::Other: break;
    }
    requestRedraw();
}

// ---- The right-click menu -------------------------------------------------------------

void Launcher::openMenu(int index, float x, float y) {
    if (index < 0 || index >= static_cast<int>(rows_.size())) return;
    const Row::Do what = rows_[static_cast<std::size_t>(index)].what;
    if (what != Row::Do::App && what != Row::Do::Clip && what != Row::Do::File) return;
    menuRow_ = index;
    menuAt_ = {x, y};
    selected_ = index;
}

void Launcher::menuAct(const std::string& id) {
    const int row = menuRow_;
    closeMenu();
    if (row < 0 || row >= static_cast<int>(rows_.size())) return;
    if (rows_[static_cast<std::size_t>(row)].what == Row::Do::Setting) {
        if (id.starts_with("choose:")) Settings::get().set(rows_[static_cast<std::size_t>(row)].text, std::atoi(id.c_str() + 7));
        rebuild();
        selected_ = std::clamp(row, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
        scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
        return;
    }
    if (rows_[static_cast<std::size_t>(row)].what == Row::Do::Clip) {
        if (id == "delclip") {
            removeClip(row);
        } else if (id == "clearclip") {
            app_.clipboard().clear();
            const int keep = selected_;
            rebuild();
            selected_ = std::clamp(keep, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
            scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
        }
        return;
    }
    if (rows_[static_cast<std::size_t>(row)].what == Row::Do::File) {
        const std::string path = rows_[static_cast<std::size_t>(row)].text;
        if (id == "openfile") {
            launch(row);
            return;
        }
        if (id == "filefolder") app_.openFolder(path.substr(0, std::max<std::size_t>(path.rfind('/'), 1)));
        else if (id == "copypath") launchCommand({"wl-copy", "--", path});
        else if (id.starts_with("sendto:") && app_.phone()) app_.phone()->sendPaths(id.substr(7), {path});
        close();
        return;
    }
    if (rows_[static_cast<std::size_t>(row)].what != Row::Do::App) return;
    const std::string appId = apps_[static_cast<std::size_t>(rows_[static_cast<std::size_t>(row)].app)].id;
    if (id == "favorite") prefs_.toggleFavorite(appId);
    else if (id == "hide") prefs_.setHidden(appId, true);
    else if (id == "unhide") prefs_.setHidden(appId, false);
    else if (id == "dock" && app_.hasDock()) app_.dock().setPinned(appId, !app_.dock().pinned(appId));
    else if (id == "desk" && app_.hasDesk()) {
        const DesktopApp& app = apps_[static_cast<std::size_t>(rows_[static_cast<std::size_t>(row)].app)];
        DeskFolder& folder = app_.deskFolder();
        const bool there = folder.hasLauncher(app);
        const std::string problem = there ? folder.trash({app.id + ".desktop"}) : folder.addLauncher(app);
        if (!problem.empty())
            app_.say("\U000F0028", there ? "Not removed from the desktop" : "Not added to the desktop", problem);
    }
    const int keep = selected_;
    rebuild();
    selected_ = std::clamp(keep, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
}

// ---- The clipboard ---------------------------------------------------------------------

void Launcher::copyClip(const Row& row) {
    const std::vector<ClipEntry>& entries = app_.clipboard().entries();
    if (row.clip >= entries.size()) return;
    const ClipEntry& entry = entries[row.clip];
    if (entry.image) {
        std::string type = Clipboard::imageType(entry.path);
        if (type.empty()) type = "image/png";
        launchCommand({"sh", "-c", "wl-copy --type \"$1\" < \"$2\"", "sh", type, entry.path});
    } else {
        launchCommand({"wl-copy", "--", entry.text});
    }
}

void Launcher::removeClip(int row) {
    if (row < 0 || row >= static_cast<int>(rows_.size()) || rows_[static_cast<std::size_t>(row)].what != Row::Do::Clip) return;
    app_.clipboard().remove(rows_[static_cast<std::size_t>(row)].clip);
    const int keep = selected_;
    rebuild();
    selected_ = std::clamp(keep, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
}

void Launcher::wordsChanged() {
    const std::string command = lowered(trimmed(query_));
    if (!command.starts_with(":un") && !command.starts_with(":fill") && !command.starts_with(":anagram") &&
        !command.starts_with(":word") && !command.starts_with(":scramble") && !command.starts_with(":blank") &&
        !command.starts_with(":solve"))
        return;
    rebuild();
    selected_ = std::clamp(selected_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
}

void Launcher::calendarsChanged() {
    const std::string command = lowered(trimmed(query_));
    if (!command.starts_with(":ev") && !command.starts_with(":cal") && !command.starts_with(":ag") && !command.starts_with(":add")) return;
    rebuild();
    selected_ = std::clamp(selected_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
    requestRedraw();
}

void Launcher::placesChanged() {
    const std::string command = lowered(trimmed(query_));
    if (!command.starts_with(":loc") && !command.starts_with(":place") && !command.starts_with(":sun")) return;
    rebuild();
    selected_ = std::clamp(selected_, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
}

void Launcher::clipboardChanged() {
    if (!lowered(trimmed(query_)).starts_with(":clip")) return;
    // The selection stays on the same entry when new ones arrive above it.
    const bool had = selected_ >= 0 && selected_ < static_cast<int>(rows_.size()) &&
                     rows_[static_cast<std::size_t>(selected_)].what == Row::Do::Clip;
    const std::size_t keep = had ? rows_[static_cast<std::size_t>(selected_)].clipHash : 0;
    rebuild();
    if (had) {
        for (std::size_t i = 0; i < rows_.size(); ++i) {
            if (rows_[i].clipHash == keep) {
                selected_ = static_cast<int>(i);
                break;
            }
        }
    }
    menuRow_ = -1;
    scroll_.setTarget(std::clamp(scroll_.target(), 0.0f, maxScroll()));
    requestRedraw();
}

std::optional<LauncherPreview> Launcher::previewOf(const Row& row) {
    if (row.what != Row::Do::Clip) return std::nullopt;
    const std::vector<ClipEntry>& entries = app_.clipboard().entries();
    if (row.clip >= entries.size()) return std::nullopt;
    const ClipEntry& entry = entries[row.clip];
    LauncherPreview preview;
    const auto isLink = [&](const std::string& scheme) {
        const std::string trimmedText = trimmed(entry.text);
        return trimmedText.starts_with(scheme) && trimmedText.find_first_of(" \t\r\n") == std::string::npos;
    };
    if (entry.image) {
        preview.image = true;
        const std::string url = "file://" + entry.path;
        preview.picture = app_.art().get("whole:" + url);
        preview.loading = app_.art().loading("whole:" + url);
        preview.info.push_back({"Type", "Image"});
        auto size = imageSizes_.find(entry.path);
        if (size == imageSizes_.end()) {
            int width = 0, height = 0;
            gdk_pixbuf_get_file_info(entry.path.c_str(), &width, &height);
            size = imageSizes_.emplace(entry.path, std::pair{width, height}).first;
        }
        if (size->second.first > 0)
            preview.info.push_back({"Dimensions", std::to_string(size->second.first) + " × " + std::to_string(size->second.second)});
        if (entry.size > 0) preview.info.push_back({"Size", byteSize(entry.size)});
    } else {
        preview.text = startOf(entry.text, 1500);
        preview.info.push_back({"Type", isLink("http://") || isLink("https://") ? "Link" : isLink("file://") ? "File" : "Text"});
        preview.info.push_back({"Size", byteSize(static_cast<std::int64_t>(entry.text.size()))});
        const std::size_t lines = static_cast<std::size_t>(std::ranges::count(entry.text, '\n')) + 1;
        if (lines > 1) preview.info.push_back({"Lines", std::to_string(lines)});
        else preview.info.push_back({"Characters", std::to_string(characters(entry.text))});
    }
    if (entry.time > 0) {
        const std::time_t seconds = static_cast<std::time_t>(entry.time / 1000);
        std::tm local{};
        localtime_r(&seconds, &local);
        char buffer[64];
        std::strftime(buffer, sizeof buffer, "%a %-d %b %Y, %H:%M", &local);
        preview.info.push_back({"Copied", buffer});
    }
    return preview;
}

// ---- Pointer --------------------------------------------------------------------------

bool Launcher::outsidePanel() const {
    if (!pointer_) return false;
    return std::ranges::none_of(scene_.popupPanels, [&](const Rect& panel) {
        return pointer_->x >= panel.x && pointer_->x < panel.x + panel.width &&
               pointer_->y >= panel.y && pointer_->y < panel.y + panel.height;
    });
}

// What the mouse points at. Never a row other than the chosen one: only one is lit, whatever moved under the mouse.
Control Launcher::aim() const {
    if (!pointer_) return {};
    const Control under = scene_.controlAt(pointer_->x, pointer_->y);
    if (under.kind == ControlKind::LauncherRow && std::atoi(under.id.c_str()) != selected_) return {};
    return under;
}

bool Launcher::pointerMoved(float x, float y) {
    bool moved = !pointer_ || pointer_->x != x || pointer_->y != y;
    const auto now = std::chrono::steady_clock::now();
    std::optional<std::pair<float, float>> real;
    if (resting_.settling()) {
        // A mouse can tell its place a thousand times a second: asking that often would be too much.
        if (rest_ && now - asked_ < 4ms) return false;
        asked_ = now;
        real = resting_.ask();
    }
    if (real) {
        std::tie(x, y) = *real;
        moved = rest_ && (rest_->x != x || rest_->y != y);
        rest_ = Point{x, y};
        placed_ = true;
    } else if (pointer_ ? moved : now - opened_ > 700ms) {
        placed_ = true;
    }
    pointer_ = Point{x, y};
    if (placed_ && moved) aimed_ = true;
    if (!aimed_) return false;
    Control control = scene_.controlAt(x, y);
    // Moving the mouse selects; scrolling under a still mouse does not.
    if (moved && control.kind == ControlKind::LauncherRow && menuRow_ < 0) {
        const int row = std::atoi(control.id.c_str());
        if (row != selected_) {
            selected_ = row;
            requestRedraw();
        }
    }
    control = aim();
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    requestRedraw();
    return true;
}

void Launcher::pointerLeft() {
    pointer_.reset();
    aimed_ = false;
    ui_.leave();
    requestRedraw();
}

void Launcher::pointerButton(bool pressed) {
    if (!open_) return;
    if (pressed) {
        if (const auto real = resting_.ask()) {
            pointer_ = rest_ = Point{real->first, real->second};
            placed_ = true;
        }
        // Where a mouse that has not moved is, is not known: its click is meant for what opened the launcher.
        if (!placed_ || outsidePanel()) {
            close();
            return;
        }
        if (pointer_) {
            aimed_ = true;
            ui_.hover(scene_.controlAt(pointer_->x, pointer_->y));
        }
        // A click anywhere but on the menu closes the menu.
        const Control under = pointer_ ? scene_.controlAt(pointer_->x, pointer_->y) : Control{};
        // A number being typed is applied by a click anywhere else.
        if (editRow_ >= 0 && !(under.kind == ControlKind::LauncherSetting && under.id == std::to_string(editRow_) + ":edit")) {
            commitEdit();
        }
        if (menuRow_ >= 0 && under.kind != ControlKind::LauncherMenuItem) {
            closeMenu();
            requestRedraw();
            return;
        }
        ui_.press();
    } else {
        activate(ui_.release());
    }
    requestRedraw();
}

void Launcher::pointerSecondary() {
    if (!open_ || !pointer_ || !placed_) return;
    const Control under = scene_.controlAt(pointer_->x, pointer_->y);
    if (under.kind != ControlKind::LauncherRow) {
        closeMenu();
    } else {
        openMenu(std::atoi(under.id.c_str()), pointer_->x, pointer_->y);
    }
    requestRedraw();
}

void Launcher::activate(const Control& clicked) {
    switch (clicked.kind) {
        case ControlKind::LauncherRow: launch(std::atoi(clicked.id.c_str())); break;
        case ControlKind::LauncherClear: setQuery(""); break;
        case ControlKind::LauncherSetting: {
            const std::size_t colon = clicked.id.find(':');
            if (colon == std::string::npos) break;
            const int index = std::atoi(clicked.id.c_str());
            selected_ = std::clamp(index, 0, std::max(0, static_cast<int>(rows_.size()) - 1));
            changeSetting(index, clicked.id.substr(colon + 1));
            break;
        }
        case ControlKind::LauncherMenuItem: menuAct(clicked.id); break;
        default: break;
    }
}

void Launcher::pointerScrolled(int steps) {
    if (!open_ || menuRow_ >= 0) return;
    const float target = scroll_.target() + static_cast<float>(steps) * launcherRowHeight * 1.5f * static_cast<float>(Settings::get().launcherScrollSpeed());
    scroll_.setTarget(std::clamp(target, 0.0f, maxScroll()));
    requestRedraw();
}

// ---- Drawing --------------------------------------------------------------------------

void Launcher::advanceAnimations() {
    const auto now = std::chrono::steady_clock::now();
    if (animating_) {
        const float elapsed = std::chrono::duration<float>(now - lastFrame_).count();
        const float seconds = std::min(elapsed, 0.05f) * theme::motionSpeed;
        ui_.advance(seconds);
        slide_.step(seconds);
        scroll_.step(seconds);
    }
    lastFrame_ = now;
}

constexpr auto blinkHalf = std::chrono::milliseconds(530);

// The phase of the blink: shown first, then hidden, and so on from the last key.
static bool blinkPhase(std::chrono::steady_clock::time_point since) {
    return ((std::chrono::steady_clock::now() - since) / blinkHalf) % 2 == 0;
}

int Launcher::blinkWait() const {
    if (!open_) return -1;
    const auto into = (std::chrono::steady_clock::now() - typedAt_) % blinkHalf;
    return static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(blinkHalf - into).count());
}

void Launcher::blinkTick() {
    if (!open_ || blinkPhase(typedAt_) == blinkShown_) return;
    blinkShown_ = !blinkShown_;
    requestRedraw();
}

LauncherState Launcher::gather() {
    if (!confirm_.empty() && std::chrono::steady_clock::now() - confirmAt_ > 4s) {
        confirm_.clear();
        rebuild();
    }
    LauncherState state;
    state.present = slide_.value();
    state.query = query_;
    const auto widthTo = [&](std::size_t at) {
        return at == 0 ? 0.0f : app_.renderer().textWidth(query_.substr(0, std::min(at, query_.size())), launcherQueryStyle());
    };
    state.caretX = widthTo(caret_);
    state.selectFromX = widthTo(std::min(anchor_, caret_));
    state.selectToX = widthTo(std::max(anchor_, caret_));
    state.caretShown = blinkPhase(typedAt_);
    state.selected = selected_;
    state.scroll = std::clamp(scroll_.value(), -40.0f, maxScroll() + 40.0f);
    state.footer = footer_;
    state.empty = empty_;
    // The icons of the rows near the view only.
    const float top = state.scroll - 3 * launcherRowHeight, bottom = state.scroll + launcherListHeight + 3 * launcherRowHeight;
    float y = 0;
    for (std::size_t i = 0; i < rows_.size(); ++i) {
        LauncherRow view = rows_[i].view;
        const float height = launcherRowHeightOf(view);
        if (static_cast<int>(i) == editRow_) {
            view.setting.editing = true;
            view.setting.value = editText_;
            view.setting.editWidth = app_.renderer().textWidth(editText_, launcherValueStyle());
            view.setting.caret = blinkPhase(typedAt_);
        }
        if (rows_[i].what == Row::Do::App && y + height >= top && y <= bottom) view.icon = iconOf(rows_[i].app);
        if (rows_[i].what == Row::Do::Clip && view.cover && y + height >= top && y <= bottom) {
            const auto& entries = app_.clipboard().entries();
            if (rows_[i].clip < entries.size()) view.icon = app_.art().get("thumb:file://" + entries[rows_[i].clip].path);
        }
        y += height;
        state.rows.push_back(std::move(view));
    }
    if (!rows_.empty() && selected_ >= 0 && selected_ < static_cast<int>(rows_.size()))
        state.preview = previewOf(rows_[static_cast<std::size_t>(selected_)]);
    if (menuRow_ >= 0 && menuRow_ < static_cast<int>(rows_.size()) && rows_[static_cast<std::size_t>(menuRow_)].what == Row::Do::Setting) {
        // The choices of a setting; the one in use has a tick.
        const Settings& settings = Settings::get();
        if (const Settings::Def* def = settings.find(rows_[static_cast<std::size_t>(menuRow_)].text)) {
            const int current = static_cast<int>(settings.value(def->key));
            float widest = 0;
            for (std::size_t k = 0; k < def->choices.size(); ++k) {
                state.menu.push_back({"choose:" + std::to_string(k), def->choices[k], static_cast<int>(k) == current ? "\U000F012C" : ""});
                widest = std::max(widest, app_.renderer().textWidth(def->choices[k], launcherMenuStyle()));
            }
            state.menuWidth = std::max(240.0f, widest + 44 + 8 + 12);
        }
        state.menuX = menuAt_.x;
        state.menuY = menuAt_.y;
    } else if (menuRow_ >= 0 && menuRow_ < static_cast<int>(rows_.size()) && rows_[static_cast<std::size_t>(menuRow_)].what == Row::Do::Clip) {
        state.menu.push_back({"delclip", "Delete from history", glyphDelete});
        state.menu.push_back({"clearclip", "Clear all history", glyphDeleteAll});
        state.menuX = menuAt_.x;
        state.menuY = menuAt_.y;
    } else if (menuRow_ >= 0 && menuRow_ < static_cast<int>(rows_.size()) && rows_[static_cast<std::size_t>(menuRow_)].what == Row::Do::File) {
        state.menu.push_back({"openfile", "Open", "\U000F03CC"});
        state.menu.push_back({"filefolder", "Open its folder", "\U000F0770"});
        state.menu.push_back({"copypath", "Copy path", glyphCopy});
        if (const Phone* phone = app_.phone(); phone && rows_[static_cast<std::size_t>(menuRow_)].expression != "folder")
            for (const PhoneDevice& device : phone->state().devices)
                if (device.connected() && device.takesFiles) state.menu.push_back({"sendto:" + device.id, "Send to " + device.name, "\U000F0552"});
        state.menuX = menuAt_.x;
        state.menuY = menuAt_.y;
    } else if (menuRow_ >= 0 && menuRow_ < static_cast<int>(rows_.size())) {
        const bool hiddenList = rows_[static_cast<std::size_t>(menuRow_)].what == Row::Do::App &&
                                prefs_.hidden(apps_[static_cast<std::size_t>(rows_[static_cast<std::size_t>(menuRow_)].app)].id);
        const bool favorite = rows_[static_cast<std::size_t>(menuRow_)].view.favorite;
        if (hiddenList) {
            state.menu.push_back({"unhide", "Unhide", glyphEye});
        } else {
            state.menu.push_back({"favorite", favorite ? "Remove from favorites" : "Add to favorites", favorite ? glyphStarOutline : "\U000F04CE"});
            state.menu.push_back({"hide", "Hide", glyphEyeOff});
            if (app_.hasDock()) {
                const bool pinned = app_.dock().pinned(apps_[static_cast<std::size_t>(rows_[static_cast<std::size_t>(menuRow_)].app)].id);
                state.menu.push_back({"dock", pinned ? "Unpin from dock" : "Pin to dock", pinned ? "\U000F0404" : "\U000F0403"});
            }
            if (app_.hasDesk()) {
                const bool there = app_.deskFolder().hasLauncher(apps_[static_cast<std::size_t>(rows_[static_cast<std::size_t>(menuRow_)].app)]);
                state.menu.push_back({"desk", there ? "Remove from desktop" : "Add to desktop", there ? "\U000F0D90" : "\U000F0379"});
            }
        }
        state.menuX = menuAt_.x;
        state.menuY = menuAt_.y;
    }
    return state;
}

void Launcher::draw() {
    if (width_ <= 0 || height_ <= 0) return;

    const int bufferWidth = static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    const int bufferHeight = static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);
    if (viewport_) {
        wp_viewport_set_destination(viewport_, width_, height_);
    } else {
        wl_surface_set_buffer_scale(surface_, static_cast<int>(scale120_ / 120));
    }
    if (!window_) {
        window_ = wl_egl_window_create(surface_, bufferWidth, bufferHeight);
        if (!window_) throw std::runtime_error("wl_egl_window_create failed");
        eglSurface_ = app_.egl().createSurface(window_);
    } else {
        wl_egl_window_resize(window_, bufferWidth, bufferHeight, 0, 0);
    }
    app_.egl().makeCurrent(eglSurface_);

    static const wl_callback_listener frameListener = {.done = onFrame};
    if (frame_) wl_callback_destroy(frame_);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    dirty_ = false;

    advanceAnimations();
    const LauncherState state = gather();
    scene_ = layoutLauncher(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    setInputRegion();
    syncGrab();
    if (pointer_ && aimed_) {
        const Control under = aim();
        // A row that is being pressed stays: the click is for it.
        if (under != ui_.hovered() && !ui_.pressed()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    animating_ = ui_.moving() || !slide_.resting() || !scroll_.resting() || !confirm_.empty();

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    renderer.clip(scene_.listClip);
    for (const Shape& shape : scene_.list.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.list.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.list.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    renderer.unclip();
    for (const Shape& shape : scene_.top.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Label& label : scene_.top.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void Launcher::setInputRegion() {
    wl_region* region = wl_compositor_create_region(app_.compositor());
    // Only the panel takes clicks, and not once it is on its way out.
    if (open_) {
        for (const Rect& panel : scene_.popupPanels)
            wl_region_add(region, static_cast<int>(panel.x), static_cast<int>(panel.y),
                          static_cast<int>(panel.width) + 1, static_cast<int>(panel.height) + 1);
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

void Launcher::onGrabCleared(void* data, hyprland_focus_grab_v1* grab) {
    auto& launcher = *static_cast<Launcher*>(data);
    hyprland_focus_grab_v1_destroy(grab);
    launcher.grab_ = nullptr;
    const bool onPanel = launcher.pointer_ && launcher.placed_ && !launcher.outsidePanel();
    const bool fresh = std::chrono::steady_clock::now() - launcher.grabStart_ < 400ms;
    if (onPanel || fresh || !launcher.open_) return;
    launcher.close();
}

void Launcher::syncGrab() {
    static const bool noGrab = std::getenv("NEWSHELL_NO_FOCUS_GRAB") != nullptr;
    if (!open_ || grab_ || grabTried_ || noGrab || !app_.focusGrabManager()) return;
    grabTried_ = true;
    grabStart_ = std::chrono::steady_clock::now();
    static const hyprland_focus_grab_v1_listener grabListener = {.cleared = onGrabCleared};
    grab_ = hyprland_focus_grab_manager_v1_create_grab(app_.focusGrabManager());
    hyprland_focus_grab_v1_add_listener(grab_, &grabListener, this);
    hyprland_focus_grab_v1_add_surface(grab_, surface_);
    hyprland_focus_grab_v1_commit(grab_);
}

void Launcher::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Launcher::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                           std::uint32_t width, std::uint32_t height) {
    auto& launcher = *static_cast<Launcher*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    launcher.width_ = width ? static_cast<int>(width) : static_cast<int>(launcherPanelWidth + 2 * launcherMargin);
    launcher.height_ = height ? static_cast<int>(height) : static_cast<int>(launcherPanelHeight + 2 * launcherMargin);
    launcher.animating_ = true;
    launcher.lastFrame_ = std::chrono::steady_clock::now();
    launcher.draw();
}

void Launcher::onClosed(void* data, zwlr_layer_surface_v1*) {
    auto& launcher = *static_cast<Launcher*>(data);
    launcher.open_ = false;
    launcher.slide_.jump(0.0f);
    launcher.slide_.setTarget(0.0f);
    launcher.drawn_ = true;
}

void Launcher::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& launcher = *static_cast<Launcher*>(data);
    if (!launcher.fractionalScale_) launcher.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Launcher::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Launcher*>(data)->setScale(scale120);
}

void Launcher::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& launcher = *static_cast<Launcher*>(data);
    wl_callback_destroy(callback);
    launcher.frame_ = nullptr;
    if (launcher.dirty_) launcher.draw();
}
