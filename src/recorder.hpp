#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "scene.hpp"

// Screen recording through a recorder program that is installed (wf-recorder, wl-screenrec or
// gpu-screen-recorder). The program runs on its own, so it keeps going if the shell restarts; the
// shell finds it again by looking at the running processes and shows its timer in the bar.
class Recorder {
public:
    using Clock = std::chrono::steady_clock;

    struct Ended {
        std::string path;   // the file, when known
        int seconds = 0;
        bool ok = false;    // the file exists and has something in it
        std::string log;    // the last of what the recorder said, when it failed
    };

    // Looks for a recorder that is already running, which is then shown and can be stopped.
    Recorder();

    // The recorder program to use: a preference of 0 picks the first one installed, 1 to 4 name
    // gpu-screen-recorder, wl-screenrec, wf-recorder and the Flatpak of gpu-screen-recorder. Empty if none is installed.
    static std::string choose(int preference);
    // The folder recordings go to ($NEWSHELL_RECORDINGS, else ~/Videos/Recordings).
    static std::string folder();
    // 1:05 or 1:02:03.
    static std::string format(int seconds);

    // Starts recording `output` as a whole, or `area` of the desktop (logical pixels, in the
    // coordinates of the whole desktop). Returns what went wrong, empty when it started.
    std::string start(const std::string& recorder, const std::string& output, std::optional<Rect> area,
                      bool desktopAudio, bool microphone);
    // Asks the recorder to finish its file.
    void stop();

    // Looks once more for a recorder somebody else started; true if one is running.
    bool look();
    bool active() const { return pid_ > 0 || starting_; }
    // Seconds recorded so far.
    int seconds() const;
    // Milliseconds until it needs a look, or -1 when nothing is going on.
    int timeout() const;
    // Looks at the recorder; returns true when what the bar shows changed.
    bool tick();
    // Set once, when a recording ended.
    std::optional<Ended> takeEnded();

private:
    bool find();       // looks through the processes for a recorder; sets pid_
    bool alive() const;

    int pid_ = 0;
    std::uint64_t startTicks_ = 0;  // when the process started, in clock ticks since boot
    std::string path_;
    bool starting_ = false;         // asked to start, the process not seen yet
    Clock::time_point startedAt_{};
    std::chrono::seconds startGrace_{4};
    Clock::time_point nextLook_{};
    Clock::time_point endingAt_{};
    bool ending_ = false;
    int lastSeconds_ = 0;
    int shownSeconds_ = -1;
    std::optional<Ended> ended_;
};
