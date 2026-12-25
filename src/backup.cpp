#include "backup.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <sstream>

#include "config.hpp"
#include "settings.hpp"

namespace backup {
namespace {

namespace fs = std::filesystem;
using Json = nlohmann::json;

constexpr const char* formatName = "newshell-backup";
constexpr const char* oldFormatName = "shell-new-backup";  // from before the name changed
constexpr int formatVersion = 1;
constexpr const char* safetyName = "newshell-before-restore.json";

std::string environment(const char* name, const std::string& otherwise) {
    const char* value = std::getenv(name);
    return value && *value ? value : otherwise;
}

std::string home() { return environment("HOME", ""); }

std::string stateDir() { return environment("XDG_STATE_HOME", home() + "/.local/state") + "/newshell"; }

// The notification state keeps its own test override, as notifications.cpp does.
std::string notificationsFile() {
    if (const char* chosen = std::getenv("NEWSHELL_STATE_DIR"); chosen && *chosen) return std::string(chosen) + "/notifications";
    return stateDir() + "/notifications";
}

std::string calendarFile() { return environment("XDG_DATA_HOME", home() + "/.local/share") + "/newshell/calendar.ics"; }

std::string readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool writeAtomic(const std::string& path, const std::string& text) {
    std::error_code error;
    fs::create_directories(fs::path(path).parent_path(), error);
    const std::string temporary = path + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc | std::ios::binary);
        if (!out) return false;
        // Calendars' addresses can be keys to them.
        fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, error);
        out << text;
        if (!out) return false;
    }
    fs::rename(temporary, path, error);
    return !error;
}

Json parseFile(const std::string& path) {
    const Json json = Json::parse(readAll(path), nullptr, false);
    return json.is_object() ? json : Json::object();
}

std::string timestamp(const char* format) {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char text[64];
    std::strftime(text, sizeof text, format, &local);
    return text;
}

std::vector<std::string> lines(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) out.push_back(line);
    return out;
}

Json stringList(const Json& value, std::size_t most) {
    Json out = Json::array();
    if (!value.is_array()) return out;
    for (const Json& item : value) {
        if (item.is_string() && !item.get<std::string>().empty() && out.size() < most) out.push_back(item);
    }
    return out;
}

}  // namespace

std::string folder() {
    return environment("XDG_DATA_HOME", home() + "/.local/share") + "/newshell/backups";
}

std::string newName() { return "newshell-backup-" + timestamp("%Y-%m-%d-%H%M%S") + ".json"; }

Result save(const std::string& path) {
    Result result;
    if (path.empty()) {
        result.message = "No file name given";
        return result;
    }
    std::error_code error;
    if (fs::is_directory(path, error)) {
        result.message = path + " is a folder; give a file name";
        return result;
    }
    Json json;
    json["format"] = formatName;
    json["version"] = formatVersion;
    json["shell"] = config::version;
    json["created"] = timestamp("%Y-%m-%dT%H:%M:%S%z");

    Json settings = Json::object();
    for (const auto& [key, value] : Settings::get().overrides()) settings[key] = value;
    json["settings"] = settings;

    const Json launcher = parseFile(stateDir() + "/launcher.json");
    Json launcherOut = Json::object();
    launcherOut["favorites"] = stringList(launcher.value("favorites", Json::array()), 500);
    launcherOut["hidden"] = stringList(launcher.value("hidden", Json::array()), 500);
    launcherOut["usage"] = launcher.contains("usage") && launcher.at("usage").is_object() ? launcher.at("usage") : Json::object();
    json["launcher"] = launcherOut;
    if (const Json dock = parseFile(stateDir() + "/dock.json"); dock.is_object() && dock.contains("pins"))
        json["dock"] = {{"pins", stringList(dock.at("pins"), 100)}};

    Json muted = Json::array();
    for (const std::string& line : lines(readAll(notificationsFile()))) {
        if (line.rfind("mute ", 0) == 0 && line.size() > 5) muted.push_back(line.substr(5));
    }
    json["notifications"] = {{"muted", muted}};

    Json wallpapers = Json::object();
    for (const std::string& line : lines(readAll(stateDir() + "/wallpapers"))) {
        const std::size_t bar = line.find('|');
        if (bar != std::string::npos && bar + 1 < line.size()) wallpapers[line.substr(0, bar)] = line.substr(bar + 1);
    }
    json["wallpapers"] = wallpapers;
    // The calendars: their addresses, and the events added to the shell's own one.
    if (const Json calendars = parseFile(stateDir() + "/calendars.json"); calendars.contains("calendars")) json["calendars"] = calendars.at("calendars");
    if (const std::string events = readAll(calendarFile()); !events.empty() && events.size() < (std::size_t{8} << 20)) json["events"] = events;

    if (!writeAtomic(path, json.dump(1, ' ', false, Json::error_handler_t::replace) + "\n")) {
        result.message = "Could not write " + path;
        return result;
    }
    result.ok = true;
    result.message = "Saved " + std::to_string(settings.size()) + " settings, " + std::to_string(launcherOut["favorites"].size()) +
                     " favourites, " + std::to_string(muted.size()) + " muted apps and " + std::to_string(wallpapers.size()) +
                     " wallpaper choices to " + path;
    return result;
}

Result load(const std::string& path) {
    Result result;
    std::error_code error;
    if (!fs::is_regular_file(path, error)) {
        result.message = "No such file: " + path;
        return result;
    }
    const Json json = Json::parse(readAll(path), nullptr, false);
    const std::string format = json.is_object() ? json.value("format", std::string{}) : std::string{};
    if (format != formatName && format != oldFormatName) {
        result.message = "This is not a NewShell backup";
        return result;
    }
    if (!json.contains("version") || !json.at("version").is_number_integer() || json.at("version").get<int>() > formatVersion) {
        result.message = "This backup is from a newer NewShell; update first";
        return result;
    }

    // The way back, unless the file being restored is that very file.
    const std::string safety = folder() + "/" + safetyName;
    std::error_code same;
    if (!fs::equivalent(path, safety, same)) save(safety);

    int settingsKept = 0, settingsIgnored = 0, favourites = 0, muted = 0, wallpapers = 0;

    if (json.contains("settings") && json.at("settings").is_object()) {
        std::map<std::string, double> values;
        const Json& section = json.at("settings");
        for (auto it = section.begin(); it != section.end(); ++it) {
            if (it.value().is_number()) values[it.key()] = it.value().get<double>();
            else ++settingsIgnored;
        }
        const auto [kept, ignored] = Settings::get().replaceAll(values);
        settingsKept = kept;
        settingsIgnored += ignored;
    }

    if (json.contains("launcher") && json.at("launcher").is_object()) {
        const Json& in = json.at("launcher");
        // The calculator's answers are not in a backup, so those already here stay.
        Json out = parseFile(stateDir() + "/launcher.json");
        out["favorites"] = stringList(in.value("favorites", Json::array()), 500);
        out["hidden"] = stringList(in.value("hidden", Json::array()), 500);
        Json usage = Json::object();
        if (in.contains("usage") && in.at("usage").is_object()) {
            const Json& used = in.at("usage");
            for (auto it = used.begin(); it != used.end() && usage.size() < 2000; ++it) {
                const Json& value = it.value();
                if (value.is_object()) usage[it.key()] = {{"count", value.value("count", 0)}, {"last", value.value("last", std::int64_t{0})}};
            }
        }
        out["usage"] = usage;
        favourites = static_cast<int>(out["favorites"].size());
        writeAtomic(stateDir() + "/launcher.json", out.dump(1) + "\n");
        // Older backups have no dock: it stays as it is.
        if (json.contains("dock") && json.at("dock").is_object() && json.at("dock").contains("pins"))
            writeAtomic(stateDir() + "/dock.json", Json{{"pins", stringList(json.at("dock").at("pins"), 100)}}.dump(1) + "\n");
    }

    if (json.contains("calendars") && json.at("calendars").is_array()) {
        Json out = parseFile(stateDir() + "/calendars.json");
        out["calendars"] = json.at("calendars");
        writeAtomic(stateDir() + "/calendars.json", out.dump(1, ' ', false, Json::error_handler_t::replace) + "\n");
    }
    if (json.contains("events") && json.at("events").is_string()) writeAtomic(calendarFile(), json.at("events").get<std::string>());

    if (json.contains("notifications") && json.at("notifications").is_object()) {
        const Json list = stringList(json.at("notifications").value("muted", Json::array()), 1000);
        std::string text;
        bool wroteDnd = false;
        for (const std::string& line : lines(readAll(notificationsFile()))) {
            if (line.rfind("mute ", 0) == 0) continue;
            if (line.rfind("dnd ", 0) == 0) wroteDnd = true;
            text += line + "\n";
        }
        if (!wroteDnd) text = "dnd 0\n" + text;
        for (const Json& app : list) {
            const std::string name = app.get<std::string>();
            if (name.find('\n') == std::string::npos) {
                text += "mute " + name + "\n";
                ++muted;
            }
        }
        writeAtomic(notificationsFile(), text);
    }

    if (json.contains("wallpapers") && json.at("wallpapers").is_object()) {
        std::string text;
        const Json& chosen = json.at("wallpapers");
        for (auto it = chosen.begin(); it != chosen.end(); ++it) {
            const std::string& monitor = it.key();
            if (!it.value().is_string()) continue;
            const std::string file = it.value().get<std::string>();
            if (file.empty() || monitor.find_first_of("|\n") != std::string::npos || file.find('\n') != std::string::npos) continue;
            text += monitor + "|" + file + "\n";
            ++wallpapers;
            if (!fs::exists(file, error)) ++result.missingWallpapers;
        }
        writeAtomic(stateDir() + "/wallpapers", text);
    }

    result.ok = true;
    result.message = "Restored " + std::to_string(settingsKept) + " settings, " + std::to_string(favourites) + " favourites, " +
                     std::to_string(muted) + " muted apps and " + std::to_string(wallpapers) + " wallpaper choices";
    if (settingsIgnored > 0) result.message += "; " + std::to_string(settingsIgnored) + " settings were not understood and skipped";
    if (result.missingWallpapers > 0)
        result.message += "; " + std::to_string(result.missingWallpapers) + " wallpaper picture" +
                          (result.missingWallpapers == 1 ? " is" : "s are") + " not on this computer";
    return result;
}

std::vector<Entry> list(std::size_t most) {
    std::vector<Entry> found;
    std::error_code error;
    for (fs::directory_iterator it(folder(), error), end; !error && it != end; it.increment(error)) {
        const fs::path& file = it->path();
        const std::string name = file.filename().string();
        if (file.extension() != ".json" || (name.rfind("newshell-", 0) != 0 && name.rfind("shell-new-", 0) != 0) || !it->is_regular_file(error)) continue;
        Entry entry;
        entry.path = file.string();
        entry.name = name;
        entry.size = static_cast<std::uint64_t>(it->file_size(error));
        const auto written = fs::last_write_time(file, error);
        entry.time = std::chrono::duration_cast<std::chrono::seconds>(
                         std::chrono::clock_cast<std::chrono::system_clock>(written).time_since_epoch())
                         .count();
        found.push_back(std::move(entry));
    }
    std::ranges::sort(found, [](const Entry& a, const Entry& b) { return a.time != b.time ? a.time > b.time : a.name > b.name; });
    if (found.size() > most) found.resize(most);
    return found;
}

}  // namespace backup
