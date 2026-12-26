#include "files.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <malloc.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <sys/vfs.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <iterator>
#include <string_view>
#include <system_error>

namespace {

using Clock = std::chrono::steady_clock;

constexpr std::size_t maxEntries = 600'000;
constexpr int maxDepth = 24;
constexpr auto stale = std::chrono::seconds(20);    // names this old are read again at the next search
constexpr auto keep = std::chrono::seconds(60);     // how long they stay after the last one

// Small letters, byte for byte, so that places in the text stay the same. Beyond ASCII this knows the accented
// letters of Latin-1 (Ä, Ö, É ...), Greek and Cyrillic, whose small ones are as long as the capitals.
std::string folded(std::string_view text) {
    std::string out(text);
    for (std::size_t i = 0; i < out.size(); ++i) {
        const auto c = static_cast<unsigned char>(out[i]);
        if (c >= 'A' && c <= 'Z') out[i] = static_cast<char>(c + 32);
        if (c < 0xC3 || i + 1 >= out.size()) continue;
        const auto next = static_cast<unsigned char>(out[i + 1]);
        if (c == 0xC3 && next >= 0x80 && next <= 0x9E && next != 0x97) {
            out[i + 1] = static_cast<char>(next + 0x20);
        } else if (c == 0xD0 && next >= 0x90 && next <= 0x9F) {
            out[i + 1] = static_cast<char>(next + 0x20);
        } else if (c == 0xD0 && next >= 0xA0 && next <= 0xAF) {
            out[i] = static_cast<char>(0xD1);
            out[i + 1] = static_cast<char>(next - 0x20);
        }
        if (c < 0xE0) ++i;
    }
    return out;
}

// Folders full of what programs made and nobody looks for by name.
bool skipped(std::string_view name) {
    static constexpr std::string_view names[] = {"node_modules", "__pycache__", "site-packages", "CMakeFiles", "lost+found", "steamapps", "compatdata", "shadercache"};
    return std::ranges::find(names, name) != std::end(names);
}

// A folder on another computer may take minutes to read, or never answer.
bool faraway(int folder) {
    struct statfs info{};
    if (fstatfs(folder, &info) != 0) return true;
    const auto type = static_cast<unsigned long>(info.f_type) & 0xffffffffUL;
    return type == 0x6969UL || type == 0x517BUL || type == 0xFF534D42UL || type == 0xFE534D42UL || type == 0x00c36400UL || type == 0x01021997UL;
}

std::vector<std::string> words(const std::string& text) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < text.size()) {
        const std::size_t start = text.find_first_not_of(' ', at);
        if (start == std::string::npos) break;
        const std::size_t end = std::min(text.find(' ', start), text.size());
        out.push_back(text.substr(start, end - start));
        at = end;
    }
    return out;
}

bool separator(char c) { return c == ' ' || c == '-' || c == '_' || c == '.' || c == '(' || c == '[' || c == ','; }

}  // namespace

std::string Files::smallLetters(const std::string& text) { return folded(text); }

Files::Files() {
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    thread_ = std::thread([this] { work(); });
}

Files::~Files() {
    {
        const std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (event_ >= 0) close(event_);
}

void Files::search(const std::string& text, std::size_t limit) {
    const std::string key = folded(text);
    if (key == wanted_) return;
    wanted_ = key;
    {
        const std::lock_guard lock(mutex_);
        request_ = key;
        limit_ = limit;
        asked_ = true;
    }
    wake_.notify_one();
}

bool Files::collect() {
    std::uint64_t counter = 0;
    while (::read(event_, &counter, sizeof counter) < 0 && errno == EINTR) {}
    const std::lock_guard lock(mutex_);
    if (!ready_) return false;
    ready_ = false;
    searched_ = std::move(resultFor_);
    found_ = std::move(result_);
    // An answer to a search that is over is of no use, and asking the same again must be possible later.
    return searched_ == wanted_;
}

// Whether something newer is asked for, or the shell ends.
bool Files::replaced() {
    const std::lock_guard lock(mutex_);
    return stop_ || asked_;
}

void Files::work() {
    // Behind everything else that wants the processor.
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 10);
    Clock::time_point read{};
    for (;;) {
        std::string text;
        std::size_t limit = 0;
        {
            std::unique_lock lock(mutex_);
            const auto wanted = [this] { return stop_ || asked_; };
            if (entries_.empty()) {
                wake_.wait(lock, wanted);
            } else if (!wake_.wait_for(lock, keep, wanted)) {
                std::string().swap(names_);
                std::string().swap(folded_);
                std::vector<Entry>().swap(entries_);
                malloc_trim(0);
                continue;
            }
            if (stop_) return;
            asked_ = false;
            text = request_;
            limit = limit_;
        }
        const auto answer = [&] {
            std::vector<Found> found = look(text, limit);
            {
                const std::lock_guard lock(mutex_);
                if (asked_ || stop_) return;
                resultFor_ = text;
                result_ = std::move(found);
                ready_ = true;
            }
            const std::uint64_t one = 1;
            [[maybe_unused]] const ssize_t written = ::write(event_, &one, sizeof one);
        };
        if (text.empty()) {
            answer();
            continue;
        }
        // With names from a moment ago the answer is there at once, and then again if they were older.
        if (!entries_.empty()) answer();
        if (entries_.empty() || Clock::now() - read > stale) {
            readNames();
            read = Clock::now();
            answer();
        }
    }
}

void Files::readNames() {
    names_.clear();
    folded_.clear();
    entries_.clear();
    const char* home = std::getenv("HOME");
    if (!home || !*home) return;
    std::string root = home;
    while (root.size() > 1 && root.back() == '/') root.pop_back();
    names_ = root;
    entries_.push_back({0, 0, static_cast<std::uint16_t>(std::min<std::size_t>(root.size(), 65535)), 0, true});

    // Folder by folder, the near ones first, so that a limit cuts off what is deepest.
    struct stat top{};
    if (stat(root.c_str(), &top) != 0) return;
    for (std::uint32_t at = 0; at < entries_.size() && entries_.size() < maxEntries; ++at) {
        if (!entries_[at].folder || entries_[at].depth >= maxDepth) continue;
        if (at % 64 == 0) {
            const std::lock_guard lock(mutex_);
            if (stop_) return;
        }
        const int folder = open(pathOf(at).c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | (at ? O_NOFOLLOW : 0));
        if (folder < 0) continue;
        struct stat info{};
        if (fstat(folder, &info) != 0 || (info.st_dev != top.st_dev && faraway(folder))) {
            close(folder);
            continue;
        }
        DIR* list = fdopendir(folder);
        if (!list) {
            close(folder);
            continue;
        }
        const auto depth = static_cast<std::uint8_t>(entries_[at].depth + 1);
        while (const dirent* item = readdir(list)) {
            if (item->d_name[0] == '.') continue;
            const std::size_t length = std::strlen(item->d_name);
            bool isFolder = item->d_type == DT_DIR;
            if (item->d_type == DT_UNKNOWN) {
                struct stat kind{};
                isFolder = fstatat(folder, item->d_name, &kind, AT_SYMLINK_NOFOLLOW) == 0 && S_ISDIR(kind.st_mode);
            }
            if (isFolder && skipped({item->d_name, length})) continue;
            if (entries_.size() >= maxEntries) break;
            entries_.push_back({static_cast<std::uint32_t>(names_.size()), at, static_cast<std::uint16_t>(length), depth, isFolder});
            names_.append(item->d_name, length);
        }
        closedir(list);
    }
    names_.shrink_to_fit();
    entries_.shrink_to_fit();
    folded_ = folded(names_);
}

std::string Files::pathOf(std::uint32_t entry) const {
    std::vector<std::uint32_t> chain;
    for (; entry != 0; entry = entries_[entry].parent) chain.push_back(entry);
    std::string path = names_.substr(0, entries_[0].length);
    for (auto it = chain.rbegin(); it != chain.rend(); ++it) {
        path += '/';
        path.append(names_, entries_[*it].name, entries_[*it].length);
    }
    return path;
}

std::vector<Files::Found> Files::look(const std::string& text, std::size_t limit) const {
    const std::vector<std::string> wanted = words(text);
    if (wanted.empty() || entries_.empty()) return {};
    struct Hit {
        std::uint32_t score, entry;
    };
    std::vector<Hit> hits;
    const std::string_view all = folded_;
    for (std::uint32_t i = 1; i < entries_.size(); ++i) {
        const Entry& entry = entries_[i];
        const std::string_view name = all.substr(entry.name, entry.length);
        std::uint32_t score = 0;
        std::size_t inName = 0;
        bool every = true;
        for (const std::string& word : wanted) {
            const std::size_t at = name.find(word);
            if (at != std::string_view::npos) {
                ++inName;
                score += at == 0 ? 0 : separator(name[at - 1]) ? 2 : 5;
                continue;
            }
            // Else a folder above it has it.
            bool above = false;
            for (std::uint32_t up = entry.parent; up != 0 && !above; up = entries_[up].parent)
                above = all.substr(entries_[up].name, entries_[up].length).find(word) != std::string_view::npos;
            if (!above) {
                every = false;
                break;
            }
            score += 6;
        }
        if (!every || inName == 0) continue;
        // The whole name, or all of it but the ending, before one that only begins with it.
        if (name == text || name.substr(0, name.rfind('.')) == text) score = 0;
        else score += 1;
        // Then the near ones, the short ones, and folders before files.
        score = score * 1000 + std::min<std::uint32_t>(entry.depth, 24) * 20 + std::min<std::uint32_t>(entry.length, 200) * 2 + (entry.folder ? 0 : 5);
        hits.push_back({score, i});
    }
    const std::size_t count = std::min(limit, hits.size());
    std::ranges::partial_sort(hits, hits.begin() + static_cast<std::ptrdiff_t>(count), [](const Hit& a, const Hit& b) {
        return a.score != b.score ? a.score < b.score : a.entry < b.entry;
    });
    std::vector<Found> found;
    for (std::size_t i = 0; i < count; ++i) {
        Found file{pathOf(hits[i].entry), entries_[hits[i].entry].folder, 0, 0};
        struct stat info{};
        if (lstat(file.path.c_str(), &info) != 0) continue;  // gone since
        file.size = info.st_size;
        file.changed = info.st_mtim.tv_sec;
        found.push_back(std::move(file));
    }
    return found;
}
