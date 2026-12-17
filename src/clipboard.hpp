#pragma once

#include <sys/types.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// One thing that was copied: text, or a picture kept as a file in the shell's state folder.
struct ClipEntry {
    bool image = false;
    std::string text;         // the copied text
    std::string path;         // a picture's file
    std::int64_t size = 0;    // a picture's size in bytes
    std::int64_t time = 0;    // when it was copied, milliseconds since the epoch
};

// The clipboard history, newest first. Two `wl-paste --watch` children report every copy (one for
// text, one for pictures); the history is kept in a file only the user can read and survives
// restarts. Needs wl-clipboard; without it the history is whatever was saved.
class Clipboard {
public:
    Clipboard();
    ~Clipboard();
    Clipboard(const Clipboard&) = delete;
    Clipboard& operator=(const Clipboard&) = delete;

    // False when wl-paste is not installed.
    bool available() const { return available_; }
    // The pipes to poll: 0 text, 1 pictures (-1 while a watcher is not running).
    int fd(int which) const { return watchers_[which].pipe; }
    // Milliseconds until a watcher that ended should be started again (-1 = nothing).
    int timeout() const;
    // Reads what has arrived and restarts watchers when it is time. True if the history changed.
    bool collect();

    const std::vector<ClipEntry>& entries() const { return entries_; }
    void remove(std::size_t index);
    // The limits in the settings changed: drop what no longer fits.
    void applyLimits() {
        trim();
        save();
    }
    void clear();

    // Adds a copy at the top (a repeat moves up instead). What collect() does with each line.
    void addText(std::string text);
    void addImage(const std::string& path, std::int64_t size);

    // The bytes of UTF-8 text from "48656c6c6f"; empty if it is not hex.
    static std::string decodeHex(std::string_view hex);
    // Valid UTF-8 without NULs: what cannot be decoded becomes U+FFFD.
    static std::string sanitized(std::string_view text);
    // "image/png" and the like from a file's first bytes; empty when it is not a picture.
    static std::string imageType(const std::string& path);
    // The history file and the pictures folder (in $XDG_STATE_HOME/newshell).
    static std::string stateFile();
    static std::string imageDirectory();

private:
    using Clock = std::chrono::steady_clock;
    struct Watcher {
        pid_t child = -1;
        int pipe = -1;
        int failures = 0;
        Clock::time_point started;
        std::optional<Clock::time_point> retryAt;
        std::string pending;  // the start of an unfinished line
    };

    void start(int which);
    void stop(int which);
    bool drain(int which);
    void add(ClipEntry entry);
    void trim();
    void load();
    void importOld();
    void save();
    bool owned(const std::string& path) const;

    bool available_ = false;
    bool dirty_ = false;
    Watcher watchers_[2];
    std::vector<ClipEntry> entries_;
    std::string file_, imageDir_;
};
