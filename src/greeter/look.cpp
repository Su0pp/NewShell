#include "look.hpp"

#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#include "files.hpp"

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace greeter {

std::string folder() {
    const std::string chosen = env("NEWSHELL_GREETER_DIR");
    return chosen.empty() ? "/var/lib/newshell-greeter" : chosen;
}

namespace {

// `place` gives the path of a wallpaper, or nothing for one that is not to be had.
template <typename Place>
Look parse(const std::string& text, Place place) {
    Look look;
    const Json json = Json::parse(text, nullptr, false);
    if (!json.is_object()) return look;
    if (const auto list = json.find("colours"); list != json.end() && list->is_array())
        for (const Json& one : *list) look.colours.push_back(one.is_number() ? std::clamp(one.get<float>(), 0.0f, 1.0f) : 0.0f);
    if (const auto map = json.find("wallpapers"); map != json.end() && map->is_object())
        for (const auto& [monitor, file] : map->items())
            if (file.is_string())
                if (const std::string path = place(file.template get<std::string>()); !path.empty()) look.wallpapers[monitor] = path;
    return look;
}

}  // namespace

Look readLook() {
    const std::string base = folder() + "/look";
    // Only files that lie there.
    return parse(readAll(base + "/look.json"), [&](const std::string& name) { return name.empty() || name.find('/') != std::string::npos ? "" : base + "/" + name; });
}

std::string asText(const Look& look) {
    return Json{{"colours", look.colours}, {"wallpapers", look.wallpapers}}.dump(-1, ' ', false, Json::error_handler_t::replace);
}

Look lookFrom(const std::string& text) {
    return parse(text, [](const std::string& path) { return path; });
}

bool wantsLook() { return access((folder() + "/look").c_str(), W_OK) == 0; }

void writeLook(const Look& look) {
    if (!wantsLook()) return;
    const std::string base = folder() + "/look";
    std::error_code error;
    std::map<std::string, std::string> copies;  // a picture -> its copy
    Json wallpapers = Json::object();
    for (const auto& [monitor, shown] : look.wallpapers) {
        const std::string& path = shown;
        if (!fs::is_regular_file(path, error)) continue;
        auto& copy = copies[path];
        if (copy.empty()) {
            struct stat info {};
            if (stat(path.c_str(), &info) != 0) continue;
            const std::size_t mark = std::hash<std::string>{}(path + "|" + std::to_string(info.st_mtim.tv_sec) + "|" + std::to_string(info.st_size));
            char name[64];
            std::snprintf(name, sizeof name, "wallpaper-%016zx", mark);
            copy = name + fs::path(path).extension().string();
            const std::string target = base + "/" + copy;
            if (!fs::exists(target, error)) {
                fs::copy_file(path, target + ".tmp", fs::copy_options::overwrite_existing, error);
                if (error) {
                    std::fprintf(stderr, "login screen: could not copy the wallpaper: %s\n", error.message().c_str());
                    copy.clear();
                    continue;
                }
                fs::permissions(target + ".tmp", fs::perms(0644), error);
                fs::rename(target + ".tmp", target, error);
            }
        }
        wallpapers[monitor] = copy;
    }
    const std::string target = base + "/look.json";
    {
        std::ofstream out(target + ".tmp", std::ios::trunc);
        out << Json{{"colours", look.colours}, {"wallpapers", wallpapers}}.dump(1, ' ', false, Json::error_handler_t::replace) << "\n";
        if (!out) return;
    }
    fs::permissions(target + ".tmp", fs::perms(0644), error);
    fs::rename(target + ".tmp", target, error);
    // Those of before go.
    std::vector<fs::path> old;
    for (fs::directory_iterator it(base, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with("wallpaper-") && std::ranges::none_of(copies, [&](const auto& copy) { return copy.second == name; })) old.push_back(it->path());
    }
    for (const fs::path& path : old) fs::remove(path, error);
}

}  // namespace greeter
