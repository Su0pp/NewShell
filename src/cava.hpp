#pragma once

#include <sys/types.h>

#include <array>
#include <chrono>
#include <optional>
#include <string>
#include <string_view>

#include "config.hpp"

// Runs cava as a child process and reads the bar heights it prints. cava only
// runs while someone wants to see the bars.
class Cava {
public:
    using Levels = std::array<float, config::visualizerBars>;  // 0 to 1

    Cava();
    ~Cava();
    Cava(const Cava&) = delete;
    Cava& operator=(const Cava&) = delete;

    // False when the cava program is not installed.
    bool available() const { return available_; }
    // Whether the bars should follow the audio. cava starts at once and stops a
    // few seconds after nobody listens, so a track change does not restart it.
    void listen(bool wanted);

    // For the event loop: the pipe to poll (-1 while cava is not running) and
    // the milliseconds until update() has something to do (-1 = nothing).
    int fd() const { return pipe_; }
    int timeout() const;
    // Starts or stops cava when it is time to.
    void update();
    // Reads what has arrived. True if the levels changed.
    bool read();

    const Levels& levels() const { return levels_; }

    // One line of cava's output, e.g. "0;512;1000;". False unless it holds
    // exactly one value for every bar.
    static bool parse(std::string_view line, Levels& levels);

private:
    using Clock = std::chrono::steady_clock;

    void start();
    void stop();
    // cava ended by itself: try again later, waiting longer each time.
    void failed(const char* how);

    bool available_ = false;
    bool wanted_ = false;
    pid_t child_ = -1;
    int pipe_ = -1;
    int failures_ = 0;  // in a row
    Clock::time_point started_;
    std::optional<Clock::time_point> startAt_;  // when to try again
    std::optional<Clock::time_point> stopAt_;   // when to stop an unused cava
    std::string pending_;                       // the start of an unfinished line
    Levels levels_{};
};
