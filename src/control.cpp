#include "control.hpp"

#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#include "backup.hpp"
#include "config.hpp"
#include "icons.hpp"
#include "steamicons.hpp"

namespace control {
namespace {

struct Command {
    const char* verb;
    std::vector<const char*> things;  // the names it goes by
    int offset;                        // from SIGRTMIN, or -1 for a plain signal in `plain`
    int plain;
    const char* about;
};

const std::vector<Command>& commands() {
    static const std::vector<Command> list = {
        {"toggle", {"launcher", "apps"}, 0, 0, "open the launcher, or close it"},
        {"toggle", {"clipboard", "clip"}, 1, 0, "open the clipboard history, or close it"},
        {"toggle", {"emoji", "emojis", "symbols"}, 9, 0, "open the emoji and symbol picker, or close it"},
        {"toggle", {"overview"}, 2, 0, "open the window overview, or close it"},
        {"toggle", {"screenshot", "capture"}, 4, 0, "open the screenshot overlay, or close it"},
        {"toggle", {"recording", "record"}, 5, 0, "start recording the screen, or stop the recording"},
        {"toggle", {"wallpapers", "wallpaper"}, -1, SIGUSR1, "open the wallpaper switcher"},
        {"toggle", {"game-mode", "game", "gamemode"}, 7, 0, "switch game mode on, or off"},
        {"toggle", {"caffeine", "awake"}, 8, 0, "keep the screen awake, or stop"},
        {"cycle", {"windows", "window"}, 3, 0, "open the overview, or move on to the next window (Alt+Tab)"},
        {"toggle", {"settings", "preferences"}, 14, 0, "open the settings window, or close it"},
        {"pick", {"color", "colour"}, 10, 0, "pick a colour from the screen, or stop"},
        {"brightness", {"up"}, 11, 0, "make the monitors 5% brighter"},
        {"brightness", {"down"}, 12, 0, "make the monitors 5% dimmer"},
        {"lock", {""}, -1, SIGUSR2, "lock the screen"},
    };
    return list;
}

void usage(std::FILE* to) {
    std::fprintf(to,
                 "usage: NewShell [--bottom] [--no-focus-grab]     start the shell\n"
                 "       NewShell <command>                        tell the running shell to do something\n\n"
                 "commands:\n");
    for (const Command& command : commands()) {
        std::string name = command.verb;
        if (command.things[0][0] != '\0') name += std::string(" ") + command.things[0];
        std::fprintf(to, "  %-22s %s\n", name.c_str(), command.about);
    }
    std::fprintf(to, "  %-22s %s\n", "game-mode hold <pid>", "keep game mode on for as long as that program runs");
    std::fprintf(to, "  %-22s %s\n", "backup [file]", "save settings, favourites, muted apps and wallpaper choices to one file");
    std::fprintf(to, "  %-22s %s\n", "restore <file>", "put such a file back (the running shell picks it up at once)");
    std::fprintf(to, "  %-22s %s\n", "greeter", "the login screen: preview, setup, remove");
    std::fprintf(to, "  %-22s %s\n", "icon <class> [pid]", "show how a window's icon is looked for (class and pid: hyprctl clients)");
}

// Whether a process has a signal blocked, as the shell has those it reads. An older shell that is
// still running wouldn't know a newer signal, and would be ended by it.
bool blocks(pid_t pid, int number) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/status");
    for (std::string line; std::getline(in, line);) {
        if (line.starts_with("SigBlk:")) return std::strtoull(line.c_str() + 7, nullptr, 16) >> (number - 1) & 1;
    }
    return false;
}

// The running shells: programs of this user made from NewShell (or shell-new, its old name) that are not themselves a command.
std::vector<pid_t> shells() {
    std::vector<pid_t> found;
    DIR* proc = opendir("/proc");
    if (!proc) return found;
    while (const dirent* entry = readdir(proc)) {
        const std::string name = entry->d_name;
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos) continue;
        const pid_t pid = static_cast<pid_t>(std::strtol(name.c_str(), nullptr, 10));
        if (pid == getpid()) continue;
        const std::string base = "/proc/" + name;
        struct stat info {};
        if (stat(base.c_str(), &info) != 0 || info.st_uid != geteuid()) continue;
        char target[4096];
        const ssize_t length = readlink((base + "/exe").c_str(), target, sizeof target - 1);
        if (length <= 0) continue;
        std::string_view exe(target, static_cast<std::size_t>(length));
        if (exe.ends_with(" (deleted)")) exe.remove_suffix(10);
        const std::size_t slash = exe.rfind('/');
        const std::string_view program = exe.substr(slash == std::string_view::npos ? 0 : slash + 1);
        if (program != "NewShell" && program != "shell-new") continue;  // shell-new: its name before
        // A command that is running at the same moment must not be taken for the shell.
        std::ifstream in(base + "/cmdline", std::ios::binary);
        const std::string line((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        bool isCommandLine = false;
        std::size_t at = line.find('\0');
        while (at != std::string::npos && at + 1 < line.size()) {
            const std::size_t next = line.find('\0', at + 1);
            const std::string_view arg(line.data() + at + 1, (next == std::string::npos ? line.size() : next) - at - 1);
            if (!arg.empty() && !arg.starts_with("--")) isCommandLine = true;
            at = next;
        }
        // Nor one the desktop portal has started to ask what to share: only a shell has this blocked.
        if (!isCommandLine && blocks(pid, SIGRTMIN)) found.push_back(pid);
    }
    closedir(proc);
    return found;
}

}  // namespace

bool tellShells(int offset) {
    const std::vector<pid_t> running = shells();
    for (const pid_t pid : running) kill(pid, SIGRTMIN + offset);
    return !running.empty();
}

bool isCommand(int argc, char** argv) {
    return argc > 1 && argv[1][0] != '-';
}

int run(int argc, char** argv) {
    const std::string_view verb = argv[1];
    if (verb == "help" || verb == "commands") {
        usage(stdout);
        return EXIT_SUCCESS;
    }
    // `NewShell icon <window class> [pid]`: how the icon of a window is looked for, step by step.
    if (verb == "icon") {
        if (argc < 3) {
            std::fprintf(stderr, "usage: %s icon <window class> [pid]\n(both are in `hyprctl clients`)\n", argv[0]);
            return EXIT_FAILURE;
        }
        AppIcons icons{std::string(config::iconTheme)};
        std::string steps;
        icons.forApp(argv[2], argc > 3 ? std::atoi(argv[3]) : 0, &steps);
        if (const std::string name = argv[2]; name.starts_with("steam_app_")) steps += "on the desktop and in the dock:\n" + steamIconSteps(name.substr(10));
        std::fputs(steps.c_str(), stdout);
        return EXIT_SUCCESS;
    }
    // `NewShell game-mode hold <pid>`: for programs that start games.
    if (verb == "game-mode") {
        const long pid = argc > 3 && std::string_view(argv[2]) == "hold" ? std::strtol(argv[3], nullptr, 10) : 0;
        if (pid <= 1 || pid > 0x7fffffff) {
            std::fprintf(stderr, "usage: %s game-mode hold <pid>\n", argv[0]);
            return EXIT_FAILURE;
        }
        const int number = SIGRTMIN + 13;
        bool told = false;
        for (const pid_t shell : shells()) {
            sigval value{};
            value.sival_int = static_cast<int>(pid);
            told |= blocks(shell, number) && sigqueue(shell, number, value) == 0;
        }
        if (told) return EXIT_SUCCESS;
        std::fprintf(stderr, "NewShell: the shell is not running, or is an older version: restart it\n");
        return EXIT_FAILURE;
    }
    // `NewShell backup [file]` and `NewShell restore <file>`.
    if (verb == "backup") {
        const std::string path = argc > 2 ? argv[2] : backup::folder() + "/" + backup::newName();
        const backup::Result result = backup::save(path);
        std::fprintf(result.ok ? stdout : stderr, "%s\n", result.message.c_str());
        return result.ok ? EXIT_SUCCESS : EXIT_FAILURE;
    }
    if (verb == "restore") {
        if (argc < 3) {
            std::fprintf(stderr, "usage: %s restore <file>\n", argv[0]);
            return EXIT_FAILURE;
        }
        const backup::Result result = backup::load(argv[2]);
        std::fprintf(result.ok ? stdout : stderr, "%s\n", result.message.c_str());
        if (!result.ok) return EXIT_FAILURE;
        // A running shell reads the new files at once; without one they are used at the next start.
        const std::vector<pid_t> running = shells();
        for (const pid_t pid : running) kill(pid, SIGRTMIN + 6);
        if (running.empty()) std::fprintf(stdout, "The shell is not running; this applies when it starts.\n");
        return EXIT_SUCCESS;
    }
    const std::string_view thing = argc > 2 ? argv[2] : "";
    for (const Command& command : commands()) {
        if (verb != command.verb && !(verb == "open" && std::string_view(command.verb) == "toggle")) continue;
        bool named = false;
        for (const char* alias : command.things) named |= thing == alias;
        if (!named) continue;
        const int number = command.offset >= 0 ? SIGRTMIN + command.offset : command.plain;
        const std::vector<pid_t> running = shells();
        if (running.empty()) {
            std::fprintf(stderr, "NewShell: the shell is not running\n");
            return EXIT_FAILURE;
        }
        for (const pid_t pid : running) kill(pid, number);
        return EXIT_SUCCESS;
    }
    std::fprintf(stderr, "NewShell: unknown command \"%s%s%s\"\n\n", argv[1], argc > 2 ? " " : "", argc > 2 ? argv[2] : "");
    usage(stderr);
    return EXIT_FAILURE;
}

}  // namespace control
