#pragma once

#include <sys/types.h>

#include <chrono>
#include <optional>
#include <vector>

// Programs that asked for game mode while they run (`NewShell game-mode hold <pid>`), such as
// games started from Pelihalli. The kernel says when one is gone, so nothing has to be switched
// off again, also when a game crashes.
class GameHold {
public:
    GameHold();
    ~GameHold();
    GameHold(const GameHold&) = delete;
    GameHold& operator=(const GameHold&) = delete;

    void add(pid_t pid);
    bool active() const { return !held_.empty() || ending_; }
    // Forgets the ones that are gone.
    void collect();

    int fd() const { return epoll_; }  // readable when one is gone
    int timeout() const;               // milliseconds until collect() has something to do, or -1

private:
    struct Held {
        pid_t pid;
        int fd;
        std::chrono::steady_clock::time_point since;
    };
    // A game's first program may hand over to another one, which is then held a moment later. That
    // happens while it starts: one that has run for longer ends game mode at once.
    static constexpr std::chrono::seconds starting{30};
    static constexpr std::chrono::seconds grace{4};

    std::vector<Held> held_;
    std::optional<std::chrono::steady_clock::time_point> ending_;
    int epoll_ = -1;
};
