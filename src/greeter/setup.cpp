// `NewShell greeter …`: a preview of the login screen, and setting it up with greetd. The login screen itself is a program
// of its own, newshell-greeter.
//
// Setting up has two halves. The first runs as the user and looks at how the session is set up (keyboard, monitors,
// which compositor); it checks the compositor's config before anything is changed. The second runs with sudo, takes
// what the first found and writes the files. Neither switches the login screen on: that is one command the user is
// told, so that nobody is locked out by surprise.
#include <pwd.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iostream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <string_view>

#include "../control.hpp"
#include "../animated.hpp"
#include "../palette.hpp"
#include "../settings.hpp"
#include "../wallpapers.hpp"
#include "../wm.hpp"
#include "accounts.hpp"
#include "files.hpp"
#include "setup.hpp"

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace greeter {
namespace {

// In front of the system's paths, for the tests.
std::string root(const std::string& path) { return env("NEWSHELL_GREETER_ROOT") + path; }

const std::string configFile = "/etc/greetd/config.toml", keptFile = "/etc/greetd/config.toml.before-newshell";
const std::string hyprFile = "/etc/greetd/newshell-hyprland.lua", niriFile = "/etc/greetd/newshell-niri.kdl";
const std::string home = "/var/lib/newshell-greeter";

// NixOS makes the files in /etc from its configuration, and greetd reads one that is not there at all.
bool onNixos() {
    std::error_code error;
    return fs::exists(root("/etc/NIXOS"), error);
}

int fail(const std::string& why) {
    std::fprintf(stderr, "%s\n", why.c_str());
    return EXIT_FAILURE;
}

bool writeAll(const std::string& path, const std::string& text) {
    std::ofstream out(path + ".tmp", std::ios::trunc | std::ios::binary);
    out << text;
    out.close();
    if (!out) return false;
    std::error_code error;
    fs::permissions(path + ".tmp", fs::perms(0644), error);
    fs::rename(path + ".tmp", path, error);
    return !error;
}

std::string find(const std::string& program) {
    std::string path = env("PATH");
    path += ":/usr/local/bin:/usr/bin:/usr/sbin:/sbin";
    for (std::size_t at = 0; at < path.size();) {
        const std::size_t end = std::min(path.find(':', at), path.size());
        const std::string file = path.substr(at, end - at) + "/" + program;
        if (end > at && file.starts_with('/') && access(file.c_str(), X_OK) == 0) return file;
        at = end + 1;
    }
    return {};
}

// What a program prints, both ways; its exit status in `status`.
std::string output(const std::vector<std::string>& command, int* status = nullptr) {
    int pipes[2];
    if (pipe(pipes) != 0) return {};
    const pid_t pid = fork();
    if (pid == 0) {
        dup2(pipes[1], 1);
        dup2(pipes[1], 2);
        close(pipes[0]);
        close(pipes[1]);
        std::vector<char*> args;
        for (const std::string& word : command) args.push_back(const_cast<char*>(word.c_str()));
        args.push_back(nullptr);
        execvp(args[0], args.data());
        _exit(127);
    }
    close(pipes[1]);
    std::string out;
    char buffer[4096];
    for (ssize_t n; (n = read(pipes[0], buffer, sizeof buffer)) > 0;) out.append(buffer, static_cast<std::size_t>(n));
    close(pipes[0]);
    int state = -1;
    if (pid > 0) waitpid(pid, &state, 0);
    if (status) *status = WIFEXITED(state) ? WEXITSTATUS(state) : 128;
    return out;
}

// Where this program is, if that is a place only root can change: greetd's user has to reach it, and it is given
// passwords.
std::string ownPath(std::string& problem) {
    std::error_code error;
    const fs::path path = fs::read_symlink("/proc/self/exe", error);
    for (fs::path at = path; !error; at = at.parent_path()) {
        struct stat info {};
        if (stat(at.c_str(), &info) != 0 || info.st_uid != 0 || (info.st_mode & S_IWOTH) || !(info.st_mode & S_IXOTH)) {
            if (env("NEWSHELL_GREETER_ROOT").empty()) problem = "The login screen needs NewShell installed for everyone. Do that first:\n  sudo meson install -C build\nand then use the installed one: /usr/local/bin/NewShell greeter setup";
            break;
        }
        if (at == at.root_path()) break;
    }
    return path.string();
}

// The login screen's own program, which lies beside this one.
std::string greeterPath(const std::string& program) { return (fs::path(program).parent_path() / "newshell-greeter").string(); }

// Only what names of layouts and connectors are made of gets into the files.
bool plain(const std::string& text) {
    return text.size() < 200 && std::ranges::all_of(text, [](unsigned char c) { return std::isalnum(c) || std::strchr("-_,:+().@/ ", c); }) &&
           text.find("..") == std::string::npos;
}
std::string word(const Json& json, const char* key) {
    const auto it = json.find(key);
    const std::string text = it != json.end() && it->is_string() ? it->get<std::string>() : "";
    return plain(text) ? text : "";
}
double amount(const Json& json, const char* key, double least, double most, double otherwise) {
    const auto it = json.find(key);
    return it != json.end() && it->is_number() ? std::clamp(it->get<double>(), least, most) : otherwise;
}

// ---- The compositor's config --------------------------------------------------------------------------------

// The greeter, and the end of the compositor with it: greetd then starts the session, or this again.
std::string startLine(const std::string& program, bool niri) {
    return program + " 2>" + home + "/state/log; " + (niri ? "niri msg action quit --skip-confirmation" : "hyprctl dispatch \"hl.dsp.exit()\"");
}

std::string hyprConfig(const Json& found, const std::string& program) {
    std::string out =
        "-- The compositor of NewShell's login screen. Written by `NewShell greeter setup`: running that again writes it anew.\n"
        "hl.monitor({ output = \"\", mode = \"preferred\", position = \"auto\", scale = \"auto\" })\n";
    for (const Json& monitor : found.value("monitors", Json::array())) {
        const std::string name = word(monitor, "name");
        if (name.empty()) continue;
        if (!monitor.value("on", true)) {
            out += std::format("hl.monitor({{ output = \"{}\", disabled = true }})\n", name);
            continue;
        }
        const int width = static_cast<int>(amount(monitor, "width", 0, 32768, 0)), height = static_cast<int>(amount(monitor, "height", 0, 32768, 0));
        const double refresh = amount(monitor, "refresh", 0, 2000000, 0) / 1000;
        const std::string mode = width && height ? std::format("{}x{}", width, height) + (refresh > 1 ? std::format("@{:.3f}", refresh) : "") : "preferred";
        out += std::format("hl.monitor({{ output = \"{}\", mode = \"{}\", position = \"{}x{}\", scale = \"{:.6g}\", transform = {} }})\n", name, mode,
                           static_cast<int>(amount(monitor, "x", -100000, 100000, 0)), static_cast<int>(amount(monitor, "y", -100000, 100000, 0)),
                           amount(monitor, "scale", 0.25, 10, 1), static_cast<int>(amount(monitor, "transform", 0, 7, 0)));
    }
    const Json keyboard = found.value("keyboard", Json::object());
    out += "hl.config({\n    input = {\n";
    for (const char* key : {"rules", "model", "layout", "variant", "options"})
        if (const std::string value = word(keyboard, key); !value.empty()) out += std::format("        kb_{} = \"{}\",\n", key, value);
    out += std::format("        numlock_by_default = {},\n    }},\n", keyboard.value("numlock", false));
    out += "    misc = {\n        disable_hyprland_logo = true,\n        disable_splash_rendering = true,\n        disable_watchdog_warning = true,\n"
           "        disable_autoreload = true,\n    },\n"
           "    ecosystem = {\n        no_update_news = true,\n        no_donation_nag = true,\n    },\n"
           "    animations = {\n        enabled = false,\n    },\n"
           "    xwayland = {\n        enabled = false,\n    },\n})\n"
           "hl.on(\"hyprland.start\", function ()\n    hl.exec_cmd([[" + startLine(program, false) + "]])\nend)\n";
    return out;
}

std::string niriConfig(const Json& found, const std::string& program) {
    static constexpr const char* turns[] = {"normal", "90", "180", "270", "flipped", "flipped-90", "flipped-180", "flipped-270"};
    std::string out = "// The compositor of NewShell's login screen. Written by `NewShell greeter setup`: running that again writes it anew.\n";
    const Json keyboard = found.value("keyboard", Json::object());
    out += "input {\n    keyboard {\n        xkb {\n";
    for (const char* key : {"rules", "model", "layout", "variant", "options"})
        if (const std::string value = word(keyboard, key); !value.empty()) out += std::format("            {} \"{}\"\n", key, value);
    out += std::string("        }\n") + (keyboard.value("numlock", false) ? "        numlock\n" : "") + "    }\n}\n";
    for (const Json& monitor : found.value("monitors", Json::array())) {
        const std::string name = word(monitor, "name");
        if (name.empty()) continue;
        if (!monitor.value("on", true)) {
            out += std::format("output \"{}\" {{\n    off\n}}\n", name);
            continue;
        }
        const int width = static_cast<int>(amount(monitor, "width", 0, 32768, 0)), height = static_cast<int>(amount(monitor, "height", 0, 32768, 0));
        out += std::format("output \"{}\" {{\n", name);
        if (width && height) out += std::format("    mode \"{}x{}@{:.3f}\"\n", width, height, amount(monitor, "refresh", 1000, 2000000, 60000) / 1000);
        out += std::format("    scale {:.6g}\n    transform \"{}\"\n    position x={} y={}\n}}\n", amount(monitor, "scale", 0.25, 10, 1),
                           turns[static_cast<int>(amount(monitor, "transform", 0, 7, 0))], static_cast<int>(amount(monitor, "x", -100000, 100000, 0)),
                           static_cast<int>(amount(monitor, "y", -100000, 100000, 0)));
    }
    return out + "hotkey-overlay {\n    skip-at-startup\n}\nanimations {\n    off\n}\nspawn-at-startup \"sh\" \"-c\" \"" + startLine(program, true) + "\"\nbinds {\n}\n";
}

// ---- What the session looks like ------------------------------------------------------------------------------

Json keyboardOf(bool niri) {
    Json out = Json::object();
    if (!niri) {
        const Json devices = Json::parse(output({"hyprctl", "-j", "devices"}), nullptr, false);
        if (!devices.is_object() || !devices.contains("keyboards")) return out;
        const Json* chosen = nullptr;
        for (const Json& keyboard : devices.at("keyboards"))
            if (!chosen || keyboard.value("main", false)) chosen = &keyboard;
        if (!chosen) return out;
        for (const char* key : {"rules", "model", "layout", "variant", "options"}) out[key] = chosen->value(key, "");
        out["numlock"] = chosen->value("numLock", false);
        return out;
    }
    // niri does not tell; its config does. Without one there the login screen asks the system, as niri itself would.
    std::string path = env("NIRI_CONFIG");
    if (path.empty()) path = (env("XDG_CONFIG_HOME").empty() ? env("HOME") + "/.config" : env("XDG_CONFIG_HOME")) + "/niri/config.kdl";
    std::ifstream in(path);
    int depth = 0, inside = 0;
    for (std::string line; std::getline(in, line);) {
        if (const std::size_t comment = line.find("//"); comment != std::string::npos) line.resize(comment);
        const std::size_t from = line.find_first_not_of(" \t");
        if (from == std::string::npos) continue;
        const std::string text = line.substr(from);
        if (text.starts_with("xkb")) inside = depth + 1;
        else if (text.starts_with("numlock")) out["numlock"] = true;
        else if (inside)
            for (const char* key : {"rules", "model", "layout", "variant", "options"}) {
                const std::size_t open = text.find('"'), shut = text.find('"', open + 1);
                if (text.starts_with(key) && open != std::string::npos && shut != std::string::npos) out[key] = text.substr(open + 1, shut - open - 1);
            }
        for (const char c : text) depth += c == '{' ? 1 : c == '}' ? -1 : 0;
        if (inside && depth < inside) inside = 0;
    }
    return out;
}

// The session this is, so that the login screen has it chosen.
std::string sessionNow(bool niri) {
    const std::vector<Session> all = sessions();
    for (const char* name : {"DESKTOP_SESSION", "XDG_SESSION_DESKTOP"})
        for (const Session& session : all)
            if (session.id == fs::path(env(name)).stem().string()) return session.id;
    for (const Session& session : all)
        if (session.id == (niri ? "niri" : "hyprland")) return session.id;
    return "";
}

std::string switchedOn() {
    std::error_code error;
    return fs::read_symlink(root("/etc/systemd/system/display-manager.service"), error).filename().string();
}

// What there is to know about this session for the compositor of the login screen.
Json lookAround(bool niri) {
    Json found = {{"niri", niri}, {"keyboard", keyboardOf(niri)}, {"monitors", Json::array()}};
    if (const auto wm = WindowManager::connect())
        for (const auto& o : wm->outputs())
            found["monitors"].push_back({{"name", o.name}, {"on", o.on}, {"width", o.width}, {"height", o.height}, {"refresh", o.refresh},
                                         {"x", o.x}, {"y", o.y}, {"transform", o.transform}, {"scale", o.scale}});
    return found;
}

// Only prints the compositor's config, for setups that are written down somewhere else.
int printConfig() {
    const bool niri = !env("NIRI_SOCKET").empty();
    if (!niri && env("HYPRLAND_INSTANCE_SIGNATURE").empty()) return fail("Run this inside your Hyprland or niri session: the login screen takes the keyboard layout and the monitors from it.");
    const Json found = lookAround(niri);
    std::string text = niri ? niriConfig(found, "newshell-greeter") : hyprConfig(found, "newshell-greeter");
    text = std::string(niri ? "//" : "--") + " The compositor of NewShell's login screen, as `NewShell greeter config` printed it." + text.substr(text.find('\n'));
    std::fputs(text.c_str(), stdout);
    return EXIT_SUCCESS;
}

// ---- Setting it up ------------------------------------------------------------------------------------------------

int setup(const std::string& program, bool sure) {
    if (geteuid() == 0 && env("NEWSHELL_GREETER_ROOT").empty()) return fail("Run this as yourself, in your session. It asks for sudo when it needs it.");
    const bool niri = !env("NIRI_SOCKET").empty();
    if (!niri && env("HYPRLAND_INSTANCE_SIGNATURE").empty()) return fail("Run this inside your Hyprland or niri session: the login screen takes the keyboard layout and the monitors from it.");
    if (find("greetd").empty()) return fail("greetd is not installed. The login screen is one for greetd; most distributions have it as a package of that name.");
    const std::string compositor = find(niri ? "niri" : "Hyprland");
    if (compositor.empty()) return fail(niri ? "niri was not found." : "Hyprland was not found.");
    if (sessions().empty()) return fail("There is nothing in /usr/share/wayland-sessions, so nobody could log in to anything.");

    Json found = lookAround(niri);
    found["compositor"] = compositor;
    found["session"] = sessionNow(niri);
    // Which graphics card, where that had to be said.
    for (const char* name : {"AQ_DRM_DEVICES", "GBM_BACKEND", "__GLX_VENDOR_LIBRARY_NAME"})
        if (const std::string value = env(name); !value.empty()) found["env"][name] = value;

    // The compositor reads the config first; one it does not like never gets to the login screen.
    std::string folder = env("XDG_RUNTIME_DIR").empty() ? "/tmp" : env("XDG_RUNTIME_DIR");
    folder += "/newshell-greeter-XXXXXX";
    if (!mkdtemp(folder.data())) return fail("No temporary folder could be made.");
    const std::string config = folder + (niri ? "/config.kdl" : "/hyprland.lua");
    writeAll(config, niri ? niriConfig(found, greeterPath(program)) : hyprConfig(found, greeterPath(program)));
    int status = 0;
    const std::string said = output(niri ? std::vector<std::string>{compositor, "validate", "-c", config} : std::vector<std::string>{compositor, "--verify-config", "--config", config}, &status);
    std::error_code error;
    if (status != 0) {
        std::fprintf(stderr, "%s\n%s does not accept the config for the login screen (left in %s). Nothing was changed.\n", said.c_str(), niri ? "niri" : "Hyprland", config.c_str());
        return EXIT_FAILURE;
    }

    const Json keyboard = found["keyboard"];
    const std::string layout = word(keyboard, "layout"), variant = word(keyboard, "variant");
    std::printf("The login screen will run on %s, with\n  keyboard   %s\n", niri ? "niri" : "Hyprland",
                layout.empty() ? "the system's layout (localectl)" : (layout + (variant.empty() ? "" : " (" + variant + ")")).c_str());
    for (const Json& monitor : found["monitors"])
        std::printf("  monitor    %s\n", (monitor["name"].get<std::string>() + (monitor["on"].get<bool>() ? std::format("  {} x {}, {:.0f} Hz, scale {:.4g}", monitor["width"].get<int>(), monitor["height"].get<int>(), monitor["refresh"].get<int>() / 1000.0, monitor["scale"].get<double>()) : "  off")).c_str());
    std::printf("\nWith sudo this writes\n  %s   (the one there now is kept as config.toml.before-newshell)\n  %s\n  %s/   the wallpaper and colours, and who logged in last\n\nIt does not switch the login screen on yet. Go on? [y/N] ",
                configFile.c_str(), (niri ? niriFile : hyprFile).c_str(), home.c_str());
    std::fflush(stdout);
    std::string answer;
    if (!sure) std::getline(std::cin, answer);
    if (!sure && answer != "y" && answer != "Y" && answer != "yes") {
        fs::remove_all(folder, error);
        std::printf("Nothing was changed.\n");
        return EXIT_SUCCESS;
    }
    writeAll(folder + "/found.json", found.dump());
    std::fflush(stdout);
    const pid_t pid = fork();
    if (pid == 0) {
        const std::string file = folder + "/found.json";
        if (geteuid() == 0) execl(program.c_str(), program.c_str(), "greeter", "install", file.c_str(), nullptr);
        else execlp("sudo", "sudo", program.c_str(), "greeter", "install", file.c_str(), nullptr);
        std::fprintf(stderr, "sudo could not be started. As root: %s greeter install %s\n", program.c_str(), file.c_str());
        _exit(127);
    }
    int state = -1;
    if (pid > 0) waitpid(pid, &state, 0);
    if (!WIFEXITED(state) || WEXITSTATUS(state) != 0) return EXIT_FAILURE;
    fs::remove_all(folder, error);

    // The running shell hands over the wallpaper and the colours, now and whenever they change.
    if (!control::tellShells(6)) std::printf("The wallpaper comes along when the shell runs next.\n");
    const std::string now = switchedOn();
    if (now == "greetd.service") {
        std::printf("\nDone. greetd is switched on already: the login screen is there after the next log out or restart.\n");
    } else {
        std::printf("\nDone. To see it first:        NewShell greeter preview\nTo switch it on:             ");
        if (!now.empty()) std::printf("sudo systemctl disable %s && ", now.c_str());
        std::printf("sudo systemctl enable greetd.service\nand then restart. To go back: ");
        std::printf("sudo systemctl disable greetd.service%s\n", now.empty() ? "" : (" && sudo systemctl enable " + now).c_str());
    }
    std::printf("Should it ever not work, Ctrl+Alt+F3 has a plain login where the last of these can be typed.\n");
    return EXIT_SUCCESS;
}

std::string quoted(const std::string& text) {
    std::string out = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') out += '\\';
        out += c;
    }
    return out + "\"";
}

// greetd's config with this as the login screen; everything else in it stays.
std::string withGreeter(const std::string& before, const std::string& command, const std::string& user) {
    std::string out, section;
    bool terminal = false, written = false;
    const std::string ours = "command = " + quoted(command) + "\nuser = " + quoted(user) + "\n";
    std::size_t at = 0;
    while (at < before.size()) {
        const std::size_t end = std::min(before.find('\n', at), before.size());
        const std::string line = before.substr(at, end - at);
        at = end + 1;
        const std::size_t from = line.find_first_not_of(" \t");
        const std::string text = from == std::string::npos ? "" : line.substr(from);
        if (text.starts_with('[')) {
            section = text.substr(0, text.find(']') + 1);
            terminal |= section == "[terminal]";
            out += line + "\n";
            if (section == "[default_session]") {
                out += ours;
                written = true;
            }
            continue;
        }
        const std::string key = text.substr(0, text.find_first_of(" \t="));
        if (section == "[default_session]" && (key == "command" || key == "user")) continue;
        out += line + "\n";
    }
    if (!written) out += "\n[default_session]\n" + ours;
    if (!terminal) out = "[terminal]\nvt = 1\n\n" + out;
    return out;
}

std::string userIn(const std::string& config) {
    bool inside = false;
    for (std::size_t at = 0; at < config.size();) {
        const std::size_t end = std::min(config.find('\n', at), config.size());
        std::string line = config.substr(at, end - at);
        at = end + 1;
        line.erase(0, std::min(line.find_first_not_of(" \t"), line.size()));
        if (line.starts_with('[')) inside = line.starts_with("[default_session]");
        if (!inside || !line.starts_with("user")) continue;
        const std::size_t open = line.find('"'), shut = line.find('"', open + 1);
        if (open != std::string::npos && shut != std::string::npos) return line.substr(open + 1, shut - open - 1);
    }
    return {};
}

int install(const std::string& program, const std::string& file) {
    if (geteuid() != 0) return fail("This half needs root: NewShell greeter setup starts it.");
    const Json found = Json::parse(readAll(file), nullptr, false);
    if (!found.is_object()) return fail("What the first half found cannot be read.");
    const bool niri = found.value("niri", false);
    // Not a path from the file: what root finds itself.
    const std::string compositor = find(niri ? "niri" : "Hyprland");
    if (compositor.empty()) return fail("The compositor was not found.");

    const std::string before = readAll(root(configFile));
    const passwd* account = nullptr;
    std::string user;
    for (const std::string& name : {userIn(before), std::string("greeter"), std::string("_greetd"), std::string("greetd")}) {
        if (name.empty() || name == "root" || !(account = getpwnam(name.c_str()))) continue;
        user = name;
        break;
    }
    if (user.empty()) return fail("greetd has no user to run login screens as. Make one, then try again:\n  sudo useradd -r -M -s /usr/bin/nologin greeter");
    const uid_t greeterUid = account->pw_uid;
    const gid_t greeterGid = account->pw_gid;
    const std::string caller = env("SUDO_UID");
    const passwd* person = getpwuid(caller.empty() ? 0 : static_cast<uid_t>(std::strtoul(caller.c_str(), nullptr, 10)));
    if (!person) return fail("Who runs this is not known.");
    const uid_t personUid = person->pw_uid;
    const gid_t personGid = person->pw_gid;
    const std::string login = person->pw_name;

    std::error_code error;
    for (const char* part : {"", "/look", "/state"}) {
        const std::string path = root(home + part);
        fs::create_directories(path, error);
        struct stat info {};
        if (lstat(path.c_str(), &info) != 0 || !S_ISDIR(info.st_mode)) return fail(path + " could not be made.");
    }
    // The person's own folder for how it looks, the login screen's own for what it keeps.
    const auto give = [&](const std::string& path, uid_t uid, gid_t gid, mode_t mode) { return lchown(path.c_str(), uid, gid) == 0 && chmod(path.c_str(), mode) == 0; };
    if (!give(root(home), 0, 0, 0755) || !give(root(home + "/look"), personUid, personGid, 0755) || !give(root(home + "/state"), greeterUid, greeterGid, 0700))
        return fail("The folders in " + home + " could not be given to their users.");
    if (const std::string last = root(home + "/state/last.json"); !fs::exists(last, error)) {
        writeAll(last, Json{{"user", login}, {"sessions", {{login, word(found, "session")}}}}.dump(1) + "\n");
        give(last, greeterUid, greeterGid, 0600);
    }

    fs::create_directories(root("/etc/greetd"), error);
    const std::string config = niri ? niriFile : hyprFile;
    if (!writeAll(root(config), niri ? niriConfig(found, greeterPath(program)) : hyprConfig(found, greeterPath(program)))) return fail(config + " could not be written.");
    std::string command = "env HOME=" + home + "/state";
    for (const char* name : {"AQ_DRM_DEVICES", "GBM_BACKEND", "__GLX_VENDOR_LIBRARY_NAME"})
        if (const std::string value = word(found.value("env", Json::object()), name); !value.empty() && value.find_first_of(" ()") == std::string::npos)
            command += std::string(" ") + name + "=" + value;
    command += " " + compositor + (niri ? " -c " : " --config ") + config;
    if (!before.empty() && before.find("newshell-") == std::string::npos && !writeAll(root(keptFile), before)) return fail("The old config could not be kept.");
    if (!writeAll(root(configFile), withGreeter(before, command, user))) return fail(configFile + " could not be written.");
    return EXIT_SUCCESS;
}

int remove(const std::string& program) {
    if (geteuid() != 0) {
        execlp("sudo", "sudo", program.c_str(), "greeter", "remove", nullptr);
        return fail("sudo could not be started. As root: " + program + " greeter remove");
    }
    std::error_code error;
    const bool ours = readAll(root(configFile)).find("newshell-") != std::string::npos;
    if (ours) {
        if (fs::exists(root(keptFile), error)) fs::rename(root(keptFile), root(configFile), error);
        else fs::remove(root(configFile), error);
        if (error) return fail(configFile + " could not be put back: " + error.message());
    }
    for (const std::string& file : {hyprFile, niriFile}) fs::remove(root(file), error);
    fs::remove_all(root(home), error);
    std::printf("The login screen is gone%s.\n", ours ? ", and greetd has its old config back" : "");
    if (switchedOn() == "greetd.service") std::printf("greetd is still switched on. Before the next restart, switch on what you used before, for example:\n  sudo systemctl disable greetd.service && sudo systemctl enable sddm.service\n");
    return EXIT_SUCCESS;
}

// Becomes that program.
int become(const std::vector<std::string>& words) {
    std::error_code error;
    const std::string program = greeterPath(fs::read_symlink("/proc/self/exe", error).string());
    std::vector<char*> args = {const_cast<char*>(program.c_str())};
    for (const std::string& word : words) args.push_back(const_cast<char*>(word.c_str()));
    args.push_back(nullptr);
    execv(program.c_str(), args.data());
    return fail(program + " could not be started: " + std::strerror(errno) + "\nIt belongs to NewShell: install it again.");
}

// A look at it, set up or not, as it would be now.
int preview() {
    Wallpapers wallpapers;
    std::vector<std::string> monitors;
    if (const auto wm = WindowManager::connect())
        for (const auto& output : wm->outputs()) monitors.push_back(output.name);
    wallpapers.setMonitors(monitors);
    wallpapers.startFollowing();
    const Settings& settings = Settings::get();
    if (palette::Seed seed; wallpapers.takeSeed(seed) && settings.themeFromWallpaper())
        theme::apply(palette::schemeFor(seed, static_cast<float>(settings.themeColourfulness())));
    return become({"preview", asText(lookOf(wallpapers, monitors))});
}

}  // namespace

Look lookOf(Wallpapers& wallpapers, std::vector<std::string> monitors) {
    Look look;
    const theme::Scheme scheme = theme::current();
    look.colours.resize(sizeof scheme / sizeof(float));
    std::memcpy(look.colours.data(), &scheme, sizeof scheme);
    monitors.emplace_back();
    for (const std::string& name : monitors) {
        const std::string path = wallpapers.current(name);
        if (path.empty()) continue;
        // Of a video or a GIF the still picture.
        std::error_code error;
        const std::string poster = Animated::kindByName(path) == Animated::Kind::None ? "" : Animated::posterFile(path);
        look.wallpapers[name] = !poster.empty() && fs::is_regular_file(poster, error) ? poster : path;
    }
    return look;
}

bool isCommand(int argc, char** argv) { return argc > 1 && std::string_view(argv[1]) == "greeter"; }

int run(int argc, char** argv) {
    const std::string_view what = argc > 2 ? argv[2] : "";
    // What greetd was told to start before the login screen was a program of its own.
    if (what.empty() && !env("GREETD_SOCK").empty()) return become({});
    if (what == "preview") return preview();
    if (what == "config") return printConfig();
    if (onNixos() && (what == "setup" || what == "install" || what == "remove"))
        return fail("On NixOS the login screen is switched on in the system's configuration:\n\n"
                    "  programs.newshell.greeter = {\n    enable = true;\n    user = \"" + std::string(env("USER").empty() ? "you" : env("USER")) + "\";\n  };\n\n"
                    "The README has the rest. `NewShell greeter config` prints a compositor config with the keyboard and monitors of this session for it.");
    if (what == "setup" || what == "install") {
        std::string problem;
        const std::string program = ownPath(problem);
        if (!problem.empty()) return fail(problem);
        if (access(greeterPath(program).c_str(), X_OK) != 0) return fail(greeterPath(program) + " is missing. It belongs to NewShell: install it again.");
        if (what == "setup") return setup(program, argc > 3 && std::string_view(argv[3]) == "--yes");
        if (argc > 3) return install(program, argv[3]);
    }
    if (what == "remove") {
        std::string ignored;
        return remove(ownPath(ignored));
    }
    std::fprintf(stderr, "usage: %s greeter preview    see the login screen, in this session\n"
                         "       %s greeter setup      make it greetd's login screen (asks first)\n"
                         "       %s greeter remove     undo that\n"
                         "       %s greeter config     print the compositor's config for it, and change nothing\n", argv[0], argv[0], argv[0], argv[0]);
    return EXIT_FAILURE;
}

}  // namespace greeter
