#include "words.hpp"

#include <glib.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <system_error>
#include <unordered_map>

namespace {

namespace fs = std::filesystem;

constexpr std::size_t longestWord = 45;

std::string dataHome() {
    const char* data = std::getenv("XDG_DATA_HOME");
    const char* home = std::getenv("HOME");
    return data && *data ? std::string(data) : std::string(home ? home : "") + "/.local/share";
}

std::u32string decode(std::string_view text) {
    std::u32string out;
    out.reserve(text.size());
    const char* at = text.data();
    const char* end = at + text.size();
    while (at < end) {
        const gunichar c = g_utf8_get_char(at);
        out += static_cast<char32_t>(c);
        at = g_utf8_next_char(at);
    }
    return out;
}

std::string encode(std::u32string_view text) {
    std::string out;
    char buffer[8];
    for (const char32_t c : text) out.append(buffer, static_cast<std::size_t>(g_unichar_to_utf8(static_cast<gunichar>(c), buffer)));
    return out;
}

// Valid UTF-8, or it is skipped.
bool valid(std::string_view text) { return g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr); }

bool isBlank(char32_t c) { return c == U'_' || c == U'?' || c == U'.' || c == U'-' || c == U'*' || c == U'•'; }

char32_t lower(char32_t c) { return static_cast<char32_t>(g_unichar_tolower(static_cast<gunichar>(c))); }
bool letter(char32_t c) { return g_unichar_isalpha(static_cast<gunichar>(c)); }

}  // namespace

std::vector<std::string> Words::directories() {
    const std::string data = dataHome();
    return {"/usr/share/dict", "/run/current-system/sw/share/dict", data + "/newshell/words", data + "/bar-new/words"};
}

Words::Words() {
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    thread_ = std::thread([this] { work(); });
}

Words::~Words() {
    {
        std::lock_guard lock(mutex_);
        stop_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (event_ >= 0) close(event_);
}

void Words::refresh() {
    // Every plain file in the folders, and the size and date of each: that is what changes.
    std::vector<std::string> files;
    std::string signature;
    std::vector<std::string> folders = directories();
    // NixOS names its list here instead of putting it in a folder.
    folders.emplace_back();
    for (const std::string& directory : folders) {
        std::error_code error;
        std::vector<std::string> names;
        if (const char* list = std::getenv("WORDLIST"); directory.empty() && list && fs::is_regular_file(list, error)) names.push_back(list);
        for (const fs::directory_entry& entry : fs::directory_iterator(directory, error)) {
            std::error_code inner;
            if (entry.is_regular_file(inner) && !entry.path().filename().string().starts_with("README"))
                names.push_back(entry.path().string());
        }
        std::ranges::sort(names);
        for (const std::string& name : names) {
            std::error_code inner;
            const auto size = fs::file_size(name, inner);
            const auto when = fs::last_write_time(name, inner).time_since_epoch().count();
            signature += name + ' ' + std::to_string(size) + ' ' + std::to_string(when) + '\n';
            files.push_back(name);
        }
    }
    if (signature == signature_ && list_) return;
    if (signature == requested_) return;
    requested_ = signature;
    busy_ = true;
    {
        std::lock_guard lock(mutex_);
        job_ = Job{signature, std::move(files)};
    }
    wake_.notify_one();
}

bool Words::collect() {
    std::uint64_t counter = 0;
    while (::read(event_, &counter, sizeof counter) < 0 && errno == EINTR) {
    }
    std::optional<Result> result;
    {
        std::lock_guard lock(mutex_);
        result.swap(result_);
    }
    if (!result) return false;
    list_ = std::move(result->list);
    signature_ = std::move(result->signature);
    // A list changed meanwhile has a newer read on its way.
    busy_ = requested_ != signature_;
    return true;
}

void Words::work() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stop_ || job_.has_value(); });
            if (stop_) return;
            job = std::move(*job_);
            job_.reset();
        }
        Result result{job.signature, read(job.files)};
        {
            std::lock_guard lock(mutex_);
            result_ = std::move(result);
        }
        const std::uint64_t one = 1;
        if (write(event_, &one, sizeof one) < 0) std::perror("eventfd");
    }
}

std::shared_ptr<const Words::List> Words::read(const std::vector<std::string>& files) {
    auto list = std::make_shared<List>();
    std::string line;
    for (const std::string& file : files) {
        std::ifstream in(file);
        while (std::getline(in, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == ' ' || line.back() == '\t')) line.pop_back();
            std::size_t start = 0;
            while (start < line.size() && (line[start] == ' ' || line[start] == '\t')) ++start;
            const std::string_view word(line.data() + start, line.size() - start);
            if (word.size() < 2 || word.size() > longestWord * 4 || !valid(word)) continue;
            std::u32string decoded = decode(word);
            if (decoded.size() < 2 || decoded.size() > longestWord) continue;
            // Only lowercase letters: no names, no hyphens, no apostrophes.
            if (!std::ranges::all_of(decoded, [](char32_t c) { return g_unichar_islower(static_cast<gunichar>(c)); })) continue;
            list->push_back(std::move(decoded));
        }
    }
    std::ranges::sort(*list);
    list->erase(std::unique(list->begin(), list->end()), list->end());
    if (list->empty()) return nullptr;
    list->shrink_to_fit();
    return list;
}

Words::Anagrams Words::anagrams(const std::string& letters, std::size_t limit) const {
    Anagrams out;
    if (!list_) return out;
    std::size_t wild = 0;
    std::unordered_map<char32_t, int> index;  // a letter's place in `have`
    std::vector<int> have;
    for (const char32_t c : decode(letters)) {
        if (c == U'?') {
            ++wild;
        } else if (letter(c)) {
            const char32_t low = lower(c);
            auto [at, added] = index.try_emplace(low, static_cast<int>(have.size()));
            if (added) have.push_back(0);
            ++have[static_cast<std::size_t>(at->second)];
        }
    }
    std::size_t n = wild;
    for (const int count : have) n += static_cast<std::size_t>(count);
    if (n == 0) return out;

    std::vector<const std::u32string*> exact, partial;
    std::vector<int> used(have.size());
    for (const std::u32string& word : *list_) {
        const std::size_t length = word.size();
        if (length > n || (length < 3 && length != n)) continue;
        std::ranges::fill(used, 0);
        std::size_t missing = 0;
        bool fits = true;
        for (const char32_t c : word) {
            const auto at = index.find(c);
            if (at == index.end() || ++used[static_cast<std::size_t>(at->second)] > have[static_cast<std::size_t>(at->second)]) {
                if (++missing > wild) {
                    fits = false;
                    break;
                }
            }
        }
        if (fits) (length == n ? exact : partial).push_back(&word);
    }
    // The list is sorted already; the shorter words go longest first, each length in order.
    std::ranges::stable_sort(partial, [](const std::u32string* a, const std::u32string* b) { return a->size() > b->size(); });
    out.exactTotal = exact.size();
    out.partialTotal = partial.size();
    for (std::size_t i = 0; i < exact.size() && i < limit; ++i) out.exact.push_back(encode(*exact[i]));
    for (std::size_t i = 0; i < partial.size() && i < limit; ++i) out.partial.push_back(encode(*partial[i]));
    return out;
}

std::size_t Words::patternLength(const std::string& pattern) {
    std::size_t count = 0;
    for (const char32_t c : decode(pattern)) count += isBlank(c) || letter(c);
    return count;
}

std::vector<std::string> Words::fit(const std::string& pattern, std::size_t limit) const {
    std::vector<std::string> out;
    if (!list_) return out;
    // A blank is kept as 0.
    std::u32string wanted;
    for (const char32_t c : decode(pattern)) {
        if (isBlank(c)) wanted += U'\0';
        else if (letter(c)) wanted += lower(c);
    }
    if (wanted.empty()) return out;
    for (const std::u32string& word : *list_) {
        if (word.size() != wanted.size()) continue;
        bool fits = true;
        for (std::size_t i = 0; fits && i < word.size(); ++i) fits = wanted[i] == U'\0' || wanted[i] == word[i];
        if (!fits) continue;
        out.push_back(encode(word));
        if (out.size() >= limit) break;
    }
    return out;
}

std::string Words::reversed(const std::string& text, bool each) {
    // A letter with the accents that follow it is one piece.
    const auto flip = [](std::string_view part) {
        std::vector<std::string> pieces;
        const char* at = part.data();
        const char* end = at + part.size();
        while (at < end) {
            const char* next = g_utf8_next_char(at);
            const gunichar c = g_utf8_get_char_validated(at, end - at) == static_cast<gunichar>(-1) ? 0xFFFD : g_utf8_get_char(at);
            if (!pieces.empty() && (g_unichar_combining_class(c) != 0 || g_unichar_type(c) == G_UNICODE_NON_SPACING_MARK ||
                                    g_unichar_type(c) == G_UNICODE_ENCLOSING_MARK || c == 0x200D || c == 0xFE0F))
                pieces.back().append(at, static_cast<std::size_t>(next - at));
            else
                pieces.emplace_back(at, static_cast<std::size_t>(next - at));
            at = next;
        }
        std::string out;
        for (auto piece = pieces.rbegin(); piece != pieces.rend(); ++piece) out += *piece;
        return out;
    };
    if (!g_utf8_validate(text.data(), static_cast<gssize>(text.size()), nullptr)) return text;
    if (!each) return flip(text);
    std::string out;
    for (std::size_t i = 0; i < text.size();) {
        const bool space = text[i] == ' ' || text[i] == '\t' || text[i] == '\n';
        std::size_t j = i;
        while (j < text.size() && (text[j] == ' ' || text[j] == '\t' || text[j] == '\n') == space) ++j;
        out += space ? text.substr(i, j - i) : flip(std::string_view(text).substr(i, j - i));
        i = j;
    }
    return out;
}
