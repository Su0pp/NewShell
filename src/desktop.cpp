#include "desktop.hpp"

#include <gio/gdesktopappinfo.h>

#include <fcntl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <csignal>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace {

constexpr std::size_t maxEntries = 6000;
constexpr std::uintmax_t maxEntrySize = 256 * 1024;

std::string environment(const char* name, const std::string& fallback) {
    const char* value = std::getenv(name);
    return value && *value ? value : fallback;
}

std::string trimmed(const std::string& text) {
    std::size_t start = 0, end = text.size();
    while (start < end && std::isspace(static_cast<unsigned char>(text[start]))) ++start;
    while (end > start && std::isspace(static_cast<unsigned char>(text[end - 1]))) --end;
    return text.substr(start, end - start);
}

std::vector<std::string> split(const std::string& text, char separator) {
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start <= text.size()) {
        const std::size_t end = std::min(text.find(separator, start), text.size());
        if (end > start) parts.push_back(text.substr(start, end - start));
        start = end + 1;
    }
    return parts;
}

// A desktop-entry string value with its escapes (\s \n \t \r \\) undone.
std::string unescaped(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            switch (text[++i]) {
                case 's': out += ' '; break;
                case 'n': out += '\n'; break;
                case 't': out += '\t'; break;
                case 'r': out += '\r'; break;
                default: out += text[i]; break;
            }
        } else {
            out += text[i];
        }
    }
    return out;
}

bool programExists(const std::string& program) {
    if (program.empty()) return true;
    if (program.find('/') != std::string::npos) return access(program.c_str(), X_OK) == 0;
    for (const std::string& folder : split(environment("PATH", "/usr/local/bin:/usr/bin:/bin"), ':')) {
        if (access((folder + "/" + program).c_str(), X_OK) == 0) return true;
    }
    return false;
}

bool listsDesktop(const std::string& list, const std::vector<std::string>& desktops) {
    for (const std::string& item : split(list, ';')) {
        if (std::ranges::find(desktops, item) != desktops.end()) return true;
    }
    return false;
}

struct Parsed {
    DesktopApp app;
    bool usable = false;
};

Parsed parseEntry(const std::string& file, const std::string& id, const std::vector<std::string>& desktops) {
    std::ifstream in(file);
    if (!in) return {};
    Parsed parsed;
    DesktopApp& app = parsed.app;
    app.id = id;
    app.file = file;
    std::string type = "Application", tryExec, onlyShowIn, notShowIn;
    bool noDisplay = false, hidden = false, inside = false, haveName = false;
    std::string line;
    while (std::getline(in, line)) {
        line = trimmed(line);
        if (line.empty() || line[0] == '#') continue;
        if (line[0] == '[') {
            inside = line == "[Desktop Entry]";
            continue;
        }
        if (!inside) continue;
        const std::size_t equals = line.find('=');
        if (equals == std::string::npos) continue;
        const std::string key = trimmed(line.substr(0, equals));
        const std::string value = trimmed(line.substr(equals + 1));
        // Only the plain keys: a translated one ("Name[fi]") is not used.
        if (key == "Type") type = value;
        else if (key == "Name") { app.name = unescaped(value); haveName = true; }
        else if (key == "GenericName") app.genericName = unescaped(value);
        else if (key == "Comment") app.comment = unescaped(value);
        else if (key == "Keywords") {
            std::string joined;
            for (const std::string& word : split(unescaped(value), ';')) joined += (joined.empty() ? "" : " ") + word;
            app.keywords = joined;
        }
        else if (key == "Icon") app.icon = value;
        else if (key == "Exec") app.exec = value;
        else if (key == "Categories") app.fileManager = (";" + value + ";").find(";FileManager;") != std::string::npos;
        else if (key == "StartupWMClass") app.wmClass = value;
        else if (key == "Path") app.path = unescaped(value);
        else if (key == "Terminal") app.terminal = value == "true";
        else if (key == "NoDisplay") noDisplay = value == "true";
        else if (key == "Hidden") hidden = value == "true";
        else if (key == "OnlyShowIn") onlyShowIn = value;
        else if (key == "NotShowIn") notShowIn = value;
        else if (key == "TryExec") tryExec = value;
    }
    if (type != "Application" || !haveName || app.exec.empty() || noDisplay || hidden) return {};
    if (!onlyShowIn.empty() && !listsDesktop(onlyShowIn, desktops)) return {};
    if (!notShowIn.empty() && listsDesktop(notShowIn, desktops)) return {};
    if (!programExists(tryExec)) return {};
    parsed.usable = true;
    return parsed;
}


}  // namespace

std::vector<DesktopApp> scanApplications() {
    const std::string home = environment("HOME", "");
    std::vector<std::string> folders;
    folders.push_back(environment("XDG_DATA_HOME", home + "/.local/share") + "/applications");
    for (const std::string& dir : split(environment("XDG_DATA_DIRS", "/usr/local/share:/usr/share"), ':'))
        folders.push_back(dir + "/applications");
    // Flatpak's exports are in XDG_DATA_DIRS on most systems; make sure of them.
    folders.push_back(home + "/.local/share/flatpak/exports/share/applications");
    folders.push_back("/var/lib/flatpak/exports/share/applications");

    std::vector<std::string> desktops;
    for (const std::string& name : split(environment("XDG_CURRENT_DESKTOP", ""), ':')) desktops.push_back(name);

    std::vector<DesktopApp> apps;
    std::set<std::string> seen;  // ids already taken: the first folder that has an id wins
    std::size_t entries = 0;
    for (const std::string& folder : folders) {
        std::error_code error;
        if (!fs::is_directory(folder, error)) continue;
        std::vector<fs::path> files;
        for (fs::recursive_directory_iterator walk(folder, fs::directory_options::skip_permission_denied, error);
             !error && walk != fs::recursive_directory_iterator(); walk.increment(error)) {
            if (walk.depth() > 3) {
                walk.disable_recursion_pending();
                continue;
            }
            if (walk->path().extension() == ".desktop") files.push_back(walk->path());
        }
        std::ranges::sort(files);
        for (const fs::path& path : files) {
            if (++entries > maxEntries) break;
            struct stat info{};
            if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
                static_cast<std::uintmax_t>(info.st_size) > maxEntrySize)
                continue;
            // The id: the path below the folder, "/" turned into "-", without ".desktop".
            std::string id = fs::relative(path, folder, error).string();
            id = id.substr(0, id.size() - 8);
            std::ranges::replace(id, '/', '-');
            if (!seen.insert(id).second) continue;  // an earlier folder has it (even if hidden there)
            Parsed parsed = parseEntry(path.string(), id, desktops);
            if (parsed.usable) apps.push_back(std::move(parsed.app));
        }
    }
    return apps;
}

std::optional<DesktopApp> readApplication(const std::string& file) {
    struct stat info{};
    if (stat(file.c_str(), &info) != 0 || !S_ISREG(info.st_mode) || static_cast<std::uintmax_t>(info.st_size) > maxEntrySize)
        return std::nullopt;
    Parsed parsed = parseEntry(file, fs::path(file).stem().string(), {});
    if (!parsed.usable) return std::nullopt;
    return std::move(parsed.app);
}

std::vector<std::string> execArguments(const DesktopApp& app, const std::string& file) {
    // First undo the quoting, as the specification says: quotes group, a backslash inside them
    // escapes one of  " ` $ \  and the argument ends at an unquoted space.
    std::vector<std::string> raw;
    std::string current;
    bool quoted = false, any = false;
    const std::string& line = app.exec;
    for (std::size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (quoted) {
            if (c == '\\' && i + 1 < line.size() && std::string("\"`$\\").find(line[i + 1]) != std::string::npos) {
                current += line[++i];
            } else if (c == '"') {
                quoted = false;
            } else {
                current += c;
            }
        } else if (c == '"') {
            quoted = true;
            any = true;
        } else if (std::isspace(static_cast<unsigned char>(c))) {
            if (any || !current.empty()) raw.push_back(current);
            current.clear();
            any = false;
        } else {
            current += c;
            any = true;
        }
    }
    if (any || !current.empty()) raw.push_back(current);

    // Then the field codes. Nothing is dropped from inside an argument but the code itself.
    std::vector<std::string> out;
    for (const std::string& argument : raw) {
        if (argument == "%i") {
            if (!app.icon.empty()) {
                out.push_back("--icon");
                out.push_back(app.icon);
            }
            continue;
        }
        std::string result;
        for (std::size_t i = 0; i < argument.size(); ++i) {
            if (argument[i] != '%' || i + 1 >= argument.size()) {
                result += argument[i];
                continue;
            }
            const char code = argument[++i];
            if (code == '%') result += '%';
            else if (code == 'c') result += app.name;
            else if (code == 'k') {}  // the entry's own path: not known here
            else if (!file.empty() && (code == 'f' || code == 'F')) result += file;
            else if (!file.empty() && (code == 'u' || code == 'U')) {
                gchar* uri = g_filename_to_uri(file.c_str(), nullptr, nullptr);
                if (uri) result += uri;
                g_free(uri);
            }
            // The rest is deprecated. Without a file nothing takes the place of one.
        }
        // An argument that was only a code ("%U") is gone altogether.
        if (result.empty() && argument.size() == 2 && argument[0] == '%') continue;
        out.push_back(result);
    }
    const bool placed = std::ranges::any_of(std::string_view("fFuU"), [&](char code) { return line.find(std::string("%") + code) != std::string::npos; });
    if (!file.empty() && !placed) out.push_back(file);
    return out;
}

bool launchCommand(const std::vector<std::string>& arguments, const std::string& directory) {
    if (arguments.empty()) return false;
    // A pipe tells the parent whether exec worked: it closes on exec, or carries errno.
    int pipeFds[2];
    if (pipe2(pipeFds, O_CLOEXEC) != 0) return false;
    const pid_t child = fork();
    if (child < 0) {
        close(pipeFds[0]);
        close(pipeFds[1]);
        return false;
    }
    if (child == 0) {
        // The middle process: start a session, then fork again so the program is no one's child.
        setsid();
        const pid_t grandchild = fork();
        if (grandchild != 0) _exit(0);
        if (!directory.empty() && chdir(directory.c_str()) != 0) {}
        const int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            dup2(null, 2);
            if (null > 2) close(null);
        }
        // Signals the shell blocks must not stay blocked in the program.
        sigset_t none;
        sigemptyset(&none);
        sigprocmask(SIG_SETMASK, &none, nullptr);
        std::vector<char*> argv;
        for (const std::string& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
        argv.push_back(nullptr);
        execvp(argv[0], argv.data());
        const int error = errno;
        if (write(pipeFds[1], &error, sizeof error) < 0) {}
        _exit(127);
    }
    close(pipeFds[1]);
    int status = 0;
    waitpid(child, &status, 0);  // the middle process leaves at once
    int error = 0;
    const ssize_t got = read(pipeFds[0], &error, sizeof error);
    close(pipeFds[0]);
    return got != static_cast<ssize_t>(sizeof error);
}

std::string usualFolderProgram() {
    std::string id;
    if (GAppInfo* usual = g_app_info_get_default_for_type("inode/directory", FALSE)) {
        if (const char* name = g_app_info_get_id(usual)) id = name;
        g_object_unref(usual);
    }
    if (id.ends_with(".desktop")) id.resize(id.size() - 8);
    return id;
}

bool launchApplication(const DesktopApp& app, const std::string& file) {
    std::vector<std::string> arguments = execArguments(app, file);
    if (arguments.empty()) return false;
    if (app.terminal) {
        // A terminal program needs a terminal around it.
        std::string terminal = environment("TERMINAL", "");
        if (terminal.empty()) {
            for (const char* candidate : {"kitty", "alacritty", "foot", "wezterm", "konsole", "gnome-terminal", "xterm"}) {
                if (programExists(candidate)) {
                    terminal = candidate;
                    break;
                }
            }
        }
        if (terminal.empty()) return false;
        std::vector<std::string> wrapped = {terminal, terminal == "gnome-terminal" ? "--" : "-e"};
        wrapped.insert(wrapped.end(), arguments.begin(), arguments.end());
        arguments = std::move(wrapped);
    }
    return launchCommand(arguments, app.path);
}
