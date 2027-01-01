// `newshell-greeter`, which greetd starts, and a look at it from within a session.
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <exception>
#include <string_view>

#include "../loaders.hpp"
#include "files.hpp"
#include "greeter.hpp"

int main(int argc, char** argv) {
    const bool preview = argc > 1 && std::string_view(argv[1]) == "preview";
    if (!preview && (argc > 1 || greeter::env("GREETD_SOCK").empty())) {
        std::fprintf(stderr, "This is NewShell's login screen, for greetd to start.\nTo see or set it up: NewShell greeter\n");
        return EXIT_FAILURE;
    }
    std::setvbuf(stdout, nullptr, _IOLBF, 0);
    std::signal(SIGPIPE, SIG_IGN);
    addPictureLoaders();
    try {
        // The shell says how it would look now.
        Greeter(argc > 2 ? greeter::lookFrom(argv[2]) : greeter::readLook(), preview).run();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "newshell-greeter: %s\n", error.what());
        return EXIT_FAILURE;
    }
    return EXIT_SUCCESS;
}
