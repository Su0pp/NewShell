#pragma once

#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Finds files and folders below the home folder by their names, for the launcher. The names are read on a
// worker thread when a search first wants them, and let go a while after the last one: nothing is kept, or
// watched, while nobody searches. Hidden files are left out, and so are folders that hold what programs made
// (node_modules, build caches and the like).
class Files {
public:
    struct Found {
        std::string path;
        bool folder = false;
        std::int64_t size = 0, changed = 0;  // changed: seconds since the epoch
    };

    Files();
    ~Files();
    Files(const Files&) = delete;
    Files& operator=(const Files&) = delete;

    // Becomes readable when a search has ended.
    int fd() const { return event_; }
    // Call when fd() is readable. True when there are new results.
    bool collect();

    // Looks for names that hold every word of the text; the folder's path may hold some of them too, but not
    // all. The one asked last counts.
    void search(const std::string& text, std::size_t limit);
    // The next search starts afresh, even for the same text.
    void forget() {
        wanted_.clear();
        searched_.clear();
        found_.clear();
    }
    // What the last finished search was for, and what it found, the best first.
    const std::string& searched() const { return searched_; }
    const std::vector<Found>& found() const { return found_; }
    // The text as search() compares it: in small letters.
    static std::string smallLetters(const std::string& text);
    bool busy() const { return wanted_ != searched_; }

private:
    // One name; its folder is another entry (the root's own is itself).
    struct Entry {
        std::uint32_t name = 0;    // where it starts in names_
        std::uint32_t parent = 0;
        std::uint16_t length = 0;
        std::uint8_t depth = 0;
        bool folder = false;
    };

    void work();
    void readNames();
    std::vector<Found> look(const std::string& text, std::size_t limit) const;
    std::string pathOf(std::uint32_t entry) const;
    bool replaced();

    int event_ = -1;
    std::string wanted_, searched_;  // main thread only
    std::vector<Found> found_;

    // The worker's own.
    std::string names_;
    std::string folded_;  // the same in small letters
    std::vector<Entry> entries_;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::string request_, resultFor_;
    std::size_t limit_ = 0;
    bool asked_ = false, ready_ = false, stop_ = false;
    std::vector<Found> result_;
    std::thread thread_;
};
