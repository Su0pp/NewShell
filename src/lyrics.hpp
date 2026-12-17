#pragma once

#include <sys/types.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// The line of lyrics being sung, as the player card draws it.
struct LyricView {
    bool loaded = false;        // timed lyrics for this song exist: the card makes room for them
    std::string text;           // the line being sung; empty before the first line
    std::size_t litBytes = 0;   // how much of it, from the start, is already sung (word timing)
    bool wordLit = false;       // the lyrics carry word timings, so litBytes means something
};

// All the lines of a song's lyrics, unchanged until other lyrics are loaded.
struct LyricLines {
    std::vector<std::string> text;  // as shown: for word-timed lines the words joined
    std::vector<double> time;       // when each line starts, in milliseconds
    bool synced = false;
    bool wordSynced = false;
    std::uint64_t id = 0;           // changes with every new set of lyrics
};

// What the media popup shows: the lines, and where the song is in them.
struct LyricList {
    std::shared_ptr<const LyricLines> lines;  // null when there are none to show
    int index = -1;                           // the line being sung, -1 before the first
    LyricView current;                        // that line with its sung words, as for the card
};

// Kaiku's lyrics, through `kaiku --ctl`:
//   watch lyrics  prints all the lyrics as one line of JSON whenever other lyrics are loaded
//   watch status  prints the player state at every change, with lyricIndex and lyricWord
// Both run only while Kaiku has a player on the bus, so nothing is polled and nothing is
// started when Kaiku is closed or not installed.
class Lyrics {
public:
    Lyrics();
    ~Lyrics();
    Lyrics(const Lyrics&) = delete;
    Lyrics& operator=(const Lyrics&) = delete;

    // Whether Kaiku has a player on the bus; starts or stops the two watchers. True if what is shown changed.
    bool setRunning(bool running);
    // Reads whatever has arrived and restarts watchers that ended. True if what is shown may
    // have changed. Cheap enough to call on every round of the event loop.
    bool process();
    // The pipes to poll (-1 while not running) and the milliseconds until process() has
    // something to do on its own (-1 = nothing).
    int fd(int which) const;
    int timeout() const;

    // The line for the player on screen. `active` says Kaiku is that player; the position is
    // where the song is, in seconds, and is used to follow word timings while it plays.
    LyricView view(bool active, double position, bool playing);
    // The whole lyrics for the player on screen, for the popup. Lines without timing are
    // listed too (lines->synced says); `index` and `current` follow as for view().
    LyricList list(bool active, double position, bool playing);
    // True while the shown lyrics have word timings, which need frequent redraws.
    bool wordTimed(bool active) const { return active && synced_ && wordSynced_ && !lines_.empty(); }

    // Parses a line of `watch lyrics`; false if it is not lyrics. Public for the tests.
    bool parseLyrics(const std::string& json);
    // Parses a line of `watch status`; true if the position in the lyrics changed.
    bool parseStatus(const std::string& json);

private:
    using Clock = std::chrono::steady_clock;

    struct Word {
        double t = 0;  // milliseconds
        std::string text;
    };
    struct Line {
        double t = 0;
        std::string text;
        std::vector<Word> words;
    };
    struct Watcher {
        explicit Watcher(const char* which) : what(which) {}
        const char* what;  // "lyrics" or "status"
        pid_t child = -1;
        int pipe = -1;
        std::string pending;
        std::optional<Clock::time_point> restartAt;
        int failures = 0;  // in a row, without a word from it
    };

    void start(Watcher& watcher);
    void stop(Watcher& watcher);
    // True if anything was read.
    bool drain(Watcher& watcher, bool lyrics);
    void follow(double position);

    bool installed_ = false;
    bool running_ = false;
    Watcher lyricsWatcher_{"lyrics"};
    Watcher statusWatcher_{"status"};

    std::vector<Line> lines_;
    bool synced_ = false;
    bool wordSynced_ = false;
    int index_ = -1;
    int word_ = -1;
    std::shared_ptr<const LyricLines> snapshot_;
    std::uint64_t serial_ = 0;
};
