#include "accounts.hpp"

#include <pwd.h>
#include <unistd.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <optional>
#include <set>

#include "files.hpp"

namespace fs = std::filesystem;

namespace greeter {
namespace {

bool inPath(const std::string& program) {
    if (program.starts_with('/')) return access(program.c_str(), X_OK) == 0;
    std::string path = env("PATH");
    if (path.empty()) path = "/usr/local/bin:/usr/bin:/bin";
    for (std::size_t at = 0; at <= path.size();) {
        const std::size_t end = std::min(path.find(':', at), path.size());
        if (end > at && access((path.substr(at, end - at) + "/" + program).c_str(), X_OK) == 0) return true;
        at = end + 1;
    }
    return false;
}

std::optional<Session> sessionFrom(const fs::path& path) {
    std::ifstream in(path);
    Session session;
    session.id = path.stem().string();
    bool inside = false, hidden = false;
    std::string tryExec;
    for (std::string line; std::getline(in, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.starts_with('[')) {
            inside = line == "[Desktop Entry]";
            continue;
        }
        const std::size_t equals = line.find('=');
        if (!inside || equals == std::string::npos) continue;
        std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        while (key.ends_with(' ')) key.pop_back();
        while (value.starts_with(' ')) value.erase(0, 1);
        if (key == "Name") session.name = value;
        else if (key == "TryExec") tryExec = value;
        else if (key == "Hidden" || key == "NoDisplay") hidden |= value == "true";
        else if (key == "Exec") {
            // Without the marks for files (%u and the like); "%%" is a percent sign.
            for (std::size_t i = 0; i < value.size(); ++i) {
                if (value[i] != '%') session.command += value[i];
                else if (++i < value.size() && value[i] == '%') session.command += '%';
            }
        } else if (key == "DesktopNames") {
            for (std::size_t at = 0; at < value.size();) {
                const std::size_t end = std::min(value.find(';', at), value.size());
                if (end > at) session.desktops.push_back(value.substr(at, end - at));
                at = end + 1;
            }
        }
    }
    while (session.command.ends_with(' ')) session.command.pop_back();
    if (hidden || session.command.empty() || (!tryExec.empty() && !inPath(tryExec))) return std::nullopt;
    if (session.name.empty()) session.name = session.id;
    if (session.desktops.empty()) session.desktops.push_back(session.id);
    return session;
}

}  // namespace

std::vector<Account> accounts() {
    std::vector<Account> out;
    std::set<std::string> seen;
    setpwent();
    while (const passwd* entry = getpwent()) {
        const std::string shell = entry->pw_shell ? entry->pw_shell : "";
        if (entry->pw_uid < 1000 || entry->pw_uid >= 60000 || shell.ends_with("nologin") || shell.ends_with("/false")) continue;
        std::string name = entry->pw_gecos ? entry->pw_gecos : "";
        name.resize(std::min(name.find(','), name.size()));
        if (!seen.insert(entry->pw_name).second) continue;
        out.push_back({entry->pw_name, name.empty() ? entry->pw_name : name});
        if (out.size() >= 200) break;
    }
    endpwent();
    std::ranges::sort(out, {}, &Account::login);
    return out;
}

std::vector<Session> sessions() {
    std::string folders = env("NEWSHELL_SESSION_DIRS");
    if (folders.empty()) {
        std::string data = env("XDG_DATA_DIRS");
        if (data.empty()) data = "/usr/local/share:/usr/share";
        for (std::size_t at = 0; at < data.size();) {
            const std::size_t end = std::min(data.find(':', at), data.size());
            if (end > at) folders += data.substr(at, end - at) + "/wayland-sessions:";
            at = end + 1;
        }
        folders += "/usr/local/share/wayland-sessions:/usr/share/wayland-sessions";
    }
    std::vector<Session> out;
    std::set<std::string> seen;
    for (std::size_t at = 0; at < folders.size();) {
        const std::size_t end = std::min(folders.find(':', at), folders.size());
        std::error_code error;
        for (fs::directory_iterator it(folders.substr(at, end - at), error); !error && it != fs::directory_iterator(); it.increment(error)) {
            // The first folder with a name has the say, also to hide one.
            if (it->path().extension() != ".desktop" || !seen.insert(it->path().filename().string()).second) continue;
            if (auto session = sessionFrom(it->path())) out.push_back(std::move(*session));
        }
        at = end + 1;
    }
    std::ranges::sort(out, {}, &Session::name);
    return out;
}

}  // namespace greeter
