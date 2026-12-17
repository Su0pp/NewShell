#pragma once

#include <condition_variable>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// The launcher's word tools: words that can be made from some letters, words that fit a pattern
// with blanks, and text the other way round. The word lists (plain files with one word per line)
// are read on a worker thread the first time they are wanted, so typing never waits for them:
//   /usr/share/dict/*                  (Arch: the `words` package)
//   $XDG_DATA_HOME/newshell/words/*   your own lists (another language, your own words)
//   $XDG_DATA_HOME/bar-new/words/*     what bar-new used, so nothing has to be moved
// Only lines that are one all-lowercase word of two letters or more count.
class Words {
public:
    Words();
    ~Words();
    Words(const Words&) = delete;
    Words& operator=(const Words&) = delete;

    // Becomes readable when a list has been read.
    int fd() const { return event_; }
    // Call when fd() is readable. True when the words changed.
    bool collect();

    // Starts reading the lists if that has not been done, or if one was added, removed or changed.
    void refresh();
    bool loaded() const { return list_ != nullptr; }
    bool loading() const { return busy_; }
    std::size_t count() const { return list_ ? list_->size() : 0; }

    struct Anagrams {
        std::vector<std::string> exact;    // use every letter, sorted
        std::vector<std::string> partial;  // fewer letters, the longest first
        std::size_t exactTotal = 0, partialTotal = 0;
    };
    // Words made from the letters of `letters`; "?" is a tile that can be any letter. Other
    // characters are ignored. At most `limit` of each kind are returned.
    Anagrams anagrams(const std::string& letters, std::size_t limit) const;
    // Words that fit `pattern`, one character for each blank (_ ? . - * •), up to `limit`.
    std::vector<std::string> fit(const std::string& pattern, std::size_t limit) const;
    // How many letters the pattern stands for (0 if there are none).
    static std::size_t patternLength(const std::string& pattern);

    // The text the other way round, a letter and its accents staying together; `each` turns
    // every word on its own and keeps the spaces where they are.
    static std::string reversed(const std::string& text, bool each);

    // Where the lists are read from.
    static std::vector<std::string> directories();

private:
    using List = std::vector<std::u32string>;
    struct Job {
        std::string signature;
        std::vector<std::string> files;
    };
    struct Result {
        std::string signature;
        std::shared_ptr<const List> list;
    };

    void work();
    static std::shared_ptr<const List> read(const std::vector<std::string>& files);

    int event_ = -1;
    std::shared_ptr<const List> list_;  // main thread only
    std::string signature_;             // of the lists now in use
    std::string requested_;             // of the last read asked for
    bool busy_ = false;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::optional<Job> job_;
    std::optional<Result> result_;
    bool stop_ = false;
    std::thread thread_;
};
