#include "lyrics.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <nlohmann/json.hpp>

namespace {

using namespace std::chrono_literals;
using Json = nlohmann::json;

constexpr std::size_t longest = 8 * 1024 * 1024;  // a whole song's lyrics as one line of JSON
constexpr auto retry = 2s;
constexpr auto retryLongest = 30s;

bool installed(std::string_view program) {
    const char* path = std::getenv("PATH");
    std::string_view rest = path ? path : "/usr/local/bin:/usr/bin:/bin";
    while (true) {
        const std::size_t colon = rest.find(':');
        const std::string_view folder = rest.substr(0, colon);
        const std::string file = std::format("{}/{}", folder.empty() ? "." : folder, program);
        if (access(file.c_str(), X_OK) == 0) return true;
        if (colon == std::string_view::npos) return false;
        rest.remove_prefix(colon + 1);
    }
}

// Reads like Json::value, but a value of the wrong kind is just missing instead of an exception.
double numberOf(const Json& object, const char* key, double fallback = 0) {
    const auto found = object.find(key);
    return found != object.end() && found->is_number() ? found->get<double>() : fallback;
}
bool flagOf(const Json& object, const char* key) {
    const auto found = object.find(key);
    return found != object.end() && found->is_boolean() && found->get<bool>();
}

std::string trimmed(const std::string& text) {
    const auto space = [](unsigned char c) { return std::isspace(c) != 0; };
    auto first = std::find_if_not(text.begin(), text.end(), space);
    auto last = std::find_if_not(text.rbegin(), std::string::const_reverse_iterator(first), space);
    return {first, last.base()};
}

}  // namespace

Lyrics::Lyrics() = default;

Lyrics::~Lyrics() {
    stop(lyricsWatcher_);
    stop(statusWatcher_);
}

bool Lyrics::setRunning(bool running) {
    if (running == running_) return false;
    running_ = running;
    if (running) {
        for (Watcher* watcher : {&lyricsWatcher_, &statusWatcher_}) {
            watcher->failures = 0;
            start(*watcher);
        }
        return false;
    }
    stop(lyricsWatcher_);
    stop(statusWatcher_);
    const bool had = !lines_.empty();
    lines_.clear();
    snapshot_.reset();
    synced_ = wordSynced_ = false;
    index_ = word_ = -1;
    return had;
}

int Lyrics::askFlatpak(const char* what) {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    if (!runtime || !*runtime) return -1;
    const std::string path = std::string(runtime) + "/app/io.github.su0pp.Kaiku/kaiku-ctl";
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path) return -1;
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return -1;
    const std::string request = Json{{"ctl", "watch"}, {"args", {what}}}.dump() + "\n";
    if (connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0 ||
        send(fd, request.data(), request.size(), MSG_NOSIGNAL) != static_cast<ssize_t>(request.size())) {
        close(fd);  // nobody there: a socket is left behind when Kaiku crashes
        return -1;
    }
    return fd;
}

void Lyrics::start(Watcher& watcher) {
    watcher.restartAt.reset();
    if (!running_ || watcher.pipe >= 0) return;
    if (const int fd = askFlatpak(watcher.what); fd >= 0) {
        watcher.pipe = fd;
        return;
    }
    if (!installed("kaiku")) {
        // The Flatpak may have its player on the bus before its socket.
        watcher.restartAt = Clock::now() + std::min(retry * (1 << std::min(watcher.failures, 4)), retryLongest);
        ++watcher.failures;
        return;
    }
    int ends[2] = {-1, -1};
    if (pipe2(ends, O_CLOEXEC) != 0) {
        watcher.restartAt = Clock::now() + retry;
        return;
    }
    fcntl(ends[0], F_SETFL, O_NONBLOCK);  // only our end

    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_addopen(&files, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addclosefrom_np(&files, 3);

    // The shell ignores SIGPIPE; the program must not, so that it notices we are gone.
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    sigset_t defaults, none;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    sigemptyset(&none);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    posix_spawnattr_setsigmask(&attributes, &none);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);

    char program[] = "kaiku";
    char control[] = "--ctl";
    char watch[] = "watch";
    std::string what = watcher.what;
    char* const arguments[] = {program, control, watch, what.data(), nullptr};
    pid_t child = -1;
    const int error = posix_spawnp(&child, program, &files, &attributes, arguments, environ);
    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attributes);
    close(ends[1]);
    if (error != 0) {
        close(ends[0]);
        const auto wait = std::min(retry * (1 << std::min(watcher.failures, 4)), retryLongest);
        ++watcher.failures;
        watcher.restartAt = Clock::now() + wait;
        return;
    }
    watcher.child = child;
    watcher.pipe = ends[0];
}

void Lyrics::stop(Watcher& watcher) {
    watcher.restartAt.reset();
    if (watcher.pipe >= 0) close(watcher.pipe);
    watcher.pipe = -1;
    if (watcher.child >= 0) {
        kill(watcher.child, SIGKILL);  // a client with nothing to save
        while (waitpid(watcher.child, nullptr, 0) < 0 && errno == EINTR) {
        }
    }
    watcher.child = -1;
    watcher.pending.clear();
}

int Lyrics::fd(int which) const { return (which == 0 ? lyricsWatcher_ : statusWatcher_).pipe; }

int Lyrics::timeout() const {
    std::optional<Clock::time_point> next;
    for (const Watcher* watcher : {&lyricsWatcher_, &statusWatcher_}) {
        if (watcher->restartAt && (!next || *watcher->restartAt < *next)) next = watcher->restartAt;
    }
    if (!next) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*next - Clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

bool Lyrics::process() {
    if (!running_) return false;
    bool changed = false;
    const auto now = Clock::now();
    for (Watcher* watcher : {&lyricsWatcher_, &statusWatcher_}) {
        if (watcher->restartAt && now >= *watcher->restartAt) start(*watcher);
    }
    changed |= drain(lyricsWatcher_, true);
    changed |= drain(statusWatcher_, false);
    return changed;
}

bool Lyrics::drain(Watcher& watcher, bool lyrics) {
    if (watcher.pipe < 0) return false;
    bool ended = false;
    char chunk[4096];
    // Bounded, so a program that never stops talking cannot hold the shell.
    for (int turn = 0; turn < 64; ++turn) {
        const ssize_t count = ::read(watcher.pipe, chunk, sizeof chunk);
        if (count > 0) {
            watcher.pending.append(chunk, static_cast<std::size_t>(count));
            watcher.failures = 0;
            if (watcher.pending.size() > longest) watcher.pending.clear();  // not honest output
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        ended = count == 0 || errno != EAGAIN;
        break;
    }

    bool changed = false;
    std::size_t from = 0;
    for (std::size_t end; (end = watcher.pending.find('\n', from)) != std::string::npos;
         from = end + 1) {
        const std::string line = watcher.pending.substr(from, end - from);
        if (line.empty()) continue;
        changed |= lyrics ? parseLyrics(line) : parseStatus(line);
    }
    watcher.pending.erase(0, from);

    if (ended) {
        // Kaiku restarted or closed: the program ends with the connection. Try again.
        stop(watcher);
        if (running_) {
            const auto wait = std::min(retry * (1 << std::min(watcher.failures, 4)), retryLongest);
            ++watcher.failures;
            watcher.restartAt = Clock::now() + wait;
        }
    }
    return changed;
}

namespace {
// The words of a timed line joined the way they are shown, and where the sung ones end.
// `line` is the whole line: words that make it up as they are get no spaces between them (Japanese).
std::string joinedWords(const std::vector<std::pair<double, std::string>>& words, int sung,
                        std::size_t& litBytes, const std::string& line) {
    std::string whole;
    for (const auto& word : words) whole += word.second;
    const bool spaces = trimmed(whole) == trimmed(line) || std::ranges::any_of(whole, [](unsigned char c) { return std::isspace(c); });
    std::string text;
    litBytes = 0;
    for (std::size_t i = 0; i < words.size(); ++i) {
        text += words[i].second;
        if (static_cast<int>(i) == sung) litBytes = text.size();
        if (!spaces && i + 1 < words.size()) text += ' ';
    }
    // Whitespace around the line is not worth showing; the lit part stays in step.
    const std::size_t lead = text.find_first_not_of(" \t\r\n");
    if (lead == std::string::npos) {
        litBytes = 0;
        return {};
    }
    text.erase(0, lead);
    litBytes = litBytes > lead ? litBytes - lead : 0;
    const std::string cut = trimmed(text);
    litBytes = std::min(litBytes, cut.size());
    return cut;
}
}  // namespace

bool Lyrics::parseLyrics(const std::string& text) {
    const Json data = Json::parse(text, nullptr, false);
    if (!data.is_object()) return false;
    std::vector<Line> lines;
    if (const auto found = data.find("lines"); found != data.end() && found->is_array()) {
        for (const Json& item : *found) {
            if (!item.is_object()) continue;
            Line line;
            line.t = numberOf(item, "t");
            if (const auto words = item.find("text"); words != item.end() && words->is_string())
                line.text = words->get<std::string>();
            if (const auto roman = item.find("roman"); roman != item.end() && roman->is_string())
                line.roman = trimmed(roman->get<std::string>());
            if (const auto list = item.find("words"); list != item.end() && list->is_array()) {
                for (const Json& entry : *list) {
                    if (!entry.is_object()) continue;
                    Word word;
                    word.t = numberOf(entry, "t");
                    if (const auto t = entry.find("text"); t != entry.end() && t->is_string())
                        word.text = t->get<std::string>();
                    if (const auto roman = entry.find("roman"); roman != entry.end() && roman->is_string())
                        word.roman = roman->get<std::string>();
                    line.words.push_back(std::move(word));
                }
            }
            if (!line.roman.empty()) {
                std::string whole;
                for (const Word& word : line.words) whole += word.roman;
                line.romanTimed = whole.starts_with(line.roman) && trimmed(whole) == line.roman;
            }
            lines.push_back(std::move(line));
        }
    }
    lines_ = std::move(lines);
    synced_ = flagOf(data, "synced");
    wordSynced_ = flagOf(data, "wordSynced");
    auto snapshot = std::make_shared<LyricLines>();
    snapshot->synced = synced_;
    snapshot->wordSynced = wordSynced_;
    snapshot->id = ++serial_;
    for (const Line& line : lines_) {
        std::string shown;
        if (wordSynced_ && !line.words.empty()) {
            std::vector<std::pair<double, std::string>> words;
            for (const Word& word : line.words) words.emplace_back(word.t, word.text);
            std::size_t unused = 0;
            shown = joinedWords(words, -1, unused, line.text);
        } else {
            shown = trimmed(line.text);
        }
        snapshot->text.push_back(std::move(shown));
        snapshot->roman.push_back(line.roman);
        snapshot->time.push_back(line.t);
    }
    snapshot_ = std::move(snapshot);
    // The status that follows says where the song is.
    index_ = word_ = -1;
    return true;
}

bool Lyrics::parseStatus(const std::string& text) {
    const Json status = Json::parse(text, nullptr, false);
    if (!status.is_object()) return false;
    if (const auto running = status.find("running");
        running != status.end() && running->is_boolean() && !running->get<bool>())
        return false;
    const auto number = [&](const char* key) {
        const double value = numberOf(status, key, -1);
        return value >= -1 && value < 1e9 ? static_cast<int>(value) : -1;
    };
    const int index = number("lyricIndex"), word = number("lyricWord");
    const bool changed = index != index_ || word != word_;
    index_ = index;
    word_ = word;
    return changed;
}

void Lyrics::follow(double position) {
    const double now = position * 1000;
    int line = -1;
    for (std::size_t i = 0; i < lines_.size(); ++i) {
        if (lines_[i].t <= now) line = static_cast<int>(i);
        else break;
    }
    int word = -1;
    if (line >= 0) {
        const auto& words = lines_[static_cast<std::size_t>(line)].words;
        for (std::size_t j = 0; j < words.size(); ++j) {
            if (words[j].t <= now) word = static_cast<int>(j);
            else break;
        }
    }
    index_ = line;
    word_ = word;
}

LyricView Lyrics::view(bool active, double position, bool playing) {
    LyricView view;
    if (!active || !running_ || lines_.empty() || !synced_) return view;
    view.loaded = true;
    // `watch status` does not report every word change, so while a word-timed song plays
    // the position is matched against the timings here.
    if (wordSynced_ && playing) follow(position);
    if (index_ < 0 || index_ >= static_cast<int>(lines_.size())) return view;
    const Line& line = lines_[static_cast<std::size_t>(index_)];
    if (wordSynced_ && !line.words.empty()) {
        std::vector<std::pair<double, std::string>> words;
        for (const Word& word : line.words) words.emplace_back(word.t, word.text);
        view.wordLit = true;
        view.text = joinedWords(words, word_, view.litBytes, line.text);
        if (line.romanTimed) {
            for (int i = 0; i <= word_ && i < static_cast<int>(line.words.size()); ++i)
                view.romanLitBytes += line.words[static_cast<std::size_t>(i)].roman.size();
            view.romanLitBytes = std::min(view.romanLitBytes, line.roman.size());
        }
    } else {
        view.text = trimmed(line.text);
    }
    return view;
}

LyricList Lyrics::list(bool active, double position, bool playing) {
    LyricList list;
    if (!active || !running_ || lines_.empty() || !snapshot_) return list;
    list.lines = snapshot_;
    if (!synced_) return list;
    list.current = view(active, position, playing);
    list.index = index_ >= 0 && index_ < static_cast<int>(lines_.size()) ? index_ : -1;
    return list;
}
