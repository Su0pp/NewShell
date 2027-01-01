
#include <algorithm>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <filesystem>
#include <string>
#include <string_view>
#include <vector>

#include "app.hpp"
#include "control.hpp"
#include "greeter/setup.hpp"
#include "loaders.hpp"
#include "share.hpp"

extern char** environ;

namespace {

// The shell was called shell-new before it was NewShell. Settings made under that name keep working:
// SHELL_NEW_* variables count as NEWSHELL_* ones that are not set, ...
void takeOldVariables() {
    std::vector<std::pair<std::string, std::string>> old;
    for (char** at = environ; at && *at; ++at) {
        const std::string_view entry = *at;
        if (!entry.starts_with("SHELL_NEW_")) continue;
        const std::size_t equals = entry.find('=');
        if (equals == std::string_view::npos) continue;
        old.emplace_back("NEWSHELL_" + std::string(entry.substr(10, equals - 10)), std::string(entry.substr(equals + 1)));
    }
    for (const auto& [name, value] : old) setenv(name.c_str(), value.c_str(), 0);
}

// ... and the folders of the old name are moved to the new one, once, before anything reads them.
void moveOldFolders() {
    namespace fs = std::filesystem;
    const char* home = std::getenv("HOME");
    const std::string base = home ? home : "";
    const auto place = [&](const char* variable, const char* otherwise) {
        const char* chosen = std::getenv(variable);
        return fs::path(chosen && *chosen ? std::string(chosen) : base + otherwise);
    };
    for (const fs::path& root : {place("XDG_STATE_HOME", "/.local/state"), place("XDG_CACHE_HOME", "/.cache"),
                                 place("XDG_DATA_HOME", "/.local/share")}) {
        std::error_code error;
        const fs::path from = root / "shell-new", to = root / "newshell";
        if (!fs::is_directory(from, error) || fs::exists(to, error)) continue;
        fs::rename(from, to, error);
        if (error) std::fprintf(stderr, "NewShell: could not move %s to %s: %s\n", from.c_str(), to.c_str(), error.message().c_str());
    }
}

}  // namespace

int main(int argc, char** argv) {
    takeOldVariables();
    // The desktop portal asks what an app may see.
    if (share::isPicker(argc, argv)) return share::run(argc, argv);
    // `NewShell toggle overview` and the like talk to the shell that is running.
    if (greeter::isCommand(argc, argv)) return greeter::run(argc, argv);
    if (control::isCommand(argc, argv)) return control::run(argc, argv);
    addPictureLoaders();

    bool atBottom = false;
    for (int i = 1; i < argc; ++i) {
        const std::string_view arg = argv[i];
        if (arg == "--bottom") {
            atBottom = true;
        } else if (arg == "--no-focus-grab") {
            // For finding out whether Hyprland's focus grab is what closes popups.
            setenv("NEWSHELL_NO_FOCUS_GRAB", "1", 1);
        } else {
            std::fprintf(stderr, "usage: %s [--bottom] [--no-focus-grab] | %s help\n", argv[0], argv[0]);
            return EXIT_FAILURE;
        }
    }

    moveOldFolders();

    // Show log lines immediately, also when piped into a file.
    std::setvbuf(stdout, nullptr, _IOLBF, 0);

    // A server hanging up during a cover download must not end the shell.
    std::signal(SIGPIPE, SIG_IGN);

    try {
        App app(atBottom);
        app.run();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "NewShell: %s\n", error.what());
        return EXIT_FAILURE;
    }
}
