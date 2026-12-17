#include "clipboard.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <nlohmann/json.hpp>

#include "config.hpp"
#include "settings.hpp"

namespace {

using Json = nlohmann::json;
namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr std::size_t maxPendingBytes = 4 * 1024 * 1024;  // one line never needs more
constexpr std::size_t maxImageBytes = 12 * 1024 * 1024;   // what the preview can load too

// Clipboards that a password manager marks are not recorded. The text goes out as one line of
// hex, so line breaks and odd characters arrive intact; head keeps a huge copy from flooding us.
const std::string textScript =
    "if wl-paste --list-types 2>/dev/null | grep -qx x-kde-passwordManagerHint; then echo; exit 0; fi; "
    "head -c " + std::to_string(200000 + 1) +
    " | od -An -v -tx1 | tr -d ' \\n'; echo";

// A picture is saved under a hash of its bytes (so the same one is stored once); its path and size
// come back as one line, "<path><tab><bytes>".
const std::string imageScript =
    "d=$1; umask 077; mkdir -p \"$d\"; t=$(mktemp \"$d/.tmp.XXXXXX\") || exit 0; "
    "head -c " + std::to_string(maxImageBytes + 1) + " > \"$t\"; "
    "n=$(wc -c < \"$t\"); if [ \"$n\" -le 0 ] || [ \"$n\" -gt " + std::to_string(maxImageBytes) +
    " ]; then rm -f \"$t\"; exit 0; fi; "
    "f=\"$d/$(sha1sum < \"$t\" | cut -c1-20).img\"; mv -f \"$t\" \"$f\"; printf '%s\\t%s\\n' \"$f\" \"$n\"";

std::string stateDirectory() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    return (state && *state ? std::string(state) : std::string(home ? home : "") + "/.local/state") + "/newshell";
}

bool installed(const char* program) {
    const char* path = std::getenv("PATH");
    if (!path) return false;
    std::string list = path;
    for (std::size_t start = 0; start <= list.size();) {
        std::size_t end = list.find(':', start);
        if (end == std::string::npos) end = list.size();
        const std::string dir = list.substr(start, end - start);
        if (!dir.empty() && access((dir + "/" + program).c_str(), X_OK) == 0) return true;
        start = end + 1;
    }
    return false;
}

std::int64_t nowMilliseconds() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch())
        .count();
}

std::string key(const ClipEntry& entry) { return (entry.image ? "i:" : "t:") + (entry.image ? entry.path : entry.text); }

}  // namespace

std::string Clipboard::stateFile() { return stateDirectory() + "/clipboard.json"; }
std::string Clipboard::imageDirectory() { return stateDirectory() + "/clipboard-images"; }

std::string Clipboard::decodeHex(std::string_view hex) {
    std::string out;
    const auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    while (!hex.empty() && std::isspace(static_cast<unsigned char>(hex.back()))) hex.remove_suffix(1);
    while (!hex.empty() && std::isspace(static_cast<unsigned char>(hex.front()))) hex.remove_prefix(1);
    if (hex.size() % 2 != 0) return {};
    out.reserve(hex.size() / 2);
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        const int high = nibble(hex[i]), low = nibble(hex[i + 1]);
        if (high < 0 || low < 0) return {};
        out += static_cast<char>(high * 16 + low);
    }
    return out;
}

std::string Clipboard::sanitized(std::string_view text) {
    std::string out;
    out.reserve(text.size());
    const auto replacement = [&] { out += "\xEF\xBF\xBD"; };
    for (std::size_t i = 0; i < text.size();) {
        const unsigned char c = static_cast<unsigned char>(text[i]);
        std::size_t length = 0;
        char32_t code = 0;
        if (c < 0x80) {
            length = 1;
            code = c;
        } else if (c >= 0xC2 && c < 0xE0) {
            length = 2;
            code = c & 0x1F;
        } else if (c >= 0xE0 && c < 0xF0) {
            length = 3;
            code = c & 0x0F;
        } else if (c >= 0xF0 && c < 0xF5) {
            length = 4;
            code = c & 0x07;
        }
        bool good = length > 0 && i + length <= text.size();
        for (std::size_t k = 1; good && k < length; ++k) {
            const unsigned char next = static_cast<unsigned char>(text[i + k]);
            if ((next & 0xC0) != 0x80) good = false;
            code = (code << 6) | (next & 0x3F);
        }
        if (good) {
            // No overlong forms, surrogates or values past U+10FFFF.
            if ((length == 3 && code < 0x800) || (length == 4 && code < 0x10000) || code > 0x10FFFF ||
                (code >= 0xD800 && code < 0xE000))
                good = false;
        }
        if (!good) {
            replacement();
            ++i;
            continue;
        }
        if (code != 0) out.append(text.substr(i, length));
        i += length;
    }
    return out;
}

std::string Clipboard::imageType(const std::string& path) {
    unsigned char head[16] = {};
    std::size_t count = 0;
    if (std::FILE* file = std::fopen(path.c_str(), "rb")) {
        count = std::fread(head, 1, sizeof head, file);
        std::fclose(file);
    }
    const auto starts = [&](const char* magic, std::size_t length, std::size_t at = 0) {
        return count >= at + length && std::memcmp(head + at, magic, length) == 0;
    };
    if (starts("\x89PNG\r\n\x1a\n", 8)) return "image/png";
    if (starts("\xff\xd8\xff", 3)) return "image/jpeg";
    if (starts("GIF8", 4)) return "image/gif";
    if (starts("RIFF", 4) && starts("WEBP", 4, 8)) return "image/webp";
    if (starts("BM", 2)) return "image/bmp";
    if (starts("II*\0", 4) || starts("MM\0*", 4)) return "image/tiff";
    return {};
}

Clipboard::Clipboard() : file_(stateFile()), imageDir_(imageDirectory()) {
    available_ = installed("wl-paste");
    load();
    if (!available_) return;
    start(0);
    start(1);
}

Clipboard::~Clipboard() {
    stop(0);
    stop(1);
}

bool Clipboard::owned(const std::string& path) const {
    return path.size() > imageDir_.size() + 1 && path.starts_with(imageDir_ + "/") && path.find("..") == std::string::npos;
}

void Clipboard::start(int which) {
    Watcher& watcher = watchers_[which];
    watcher.retryAt.reset();
    watcher.started = Clock::now();
    int ends[2] = {-1, -1};
    if (pipe2(ends, O_CLOEXEC) != 0) return;
    fcntl(ends[0], F_SETFL, O_NONBLOCK);

    std::vector<std::string> words = {"wl-paste", "--type", which == 0 ? "text" : "image", "--watch", "sh", "-c",
                                      which == 0 ? textScript : imageScript};
    if (which == 1) {
        words.push_back("sh");
        words.push_back(imageDir_);
    }
    std::vector<char*> arguments;
    for (std::string& word : words) arguments.push_back(word.data());
    arguments.push_back(nullptr);

    const pid_t parent = getpid();
    const pid_t child = fork();
    if (child < 0) {
        close(ends[0]);
        close(ends[1]);
        return;
    }
    if (child == 0) {
        // Only calls that are safe between fork and exec. The child must not outlive the shell.
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent) _exit(1);
        dup2(ends[1], STDOUT_FILENO);
        const int none = open("/dev/null", O_RDWR);
        if (none >= 0) {
            dup2(none, STDIN_FILENO);
            dup2(none, STDERR_FILENO);
        }
        for (int fd = 3; fd < 1024; ++fd) close(fd);
        sigset_t empty;
        sigemptyset(&empty);
        sigprocmask(SIG_SETMASK, &empty, nullptr);
        signal(SIGPIPE, SIG_DFL);
        execvp("wl-paste", arguments.data());
        _exit(127);
    }
    close(ends[1]);
    watcher.child = child;
    watcher.pipe = ends[0];
}

void Clipboard::stop(int which) {
    Watcher& watcher = watchers_[which];
    if (watcher.pipe >= 0) close(watcher.pipe);
    watcher.pipe = -1;
    if (watcher.child >= 0) {
        kill(watcher.child, SIGTERM);
        while (waitpid(watcher.child, nullptr, 0) < 0 && errno == EINTR) {
        }
    }
    watcher.child = -1;
    watcher.pending.clear();
}

int Clipboard::timeout() const {
    std::optional<Clock::time_point> next;
    for (const Watcher& watcher : watchers_) {
        if (watcher.retryAt && (!next || *watcher.retryAt < *next)) next = watcher.retryAt;
    }
    if (!next) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*next - Clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

bool Clipboard::drain(int which) {
    Watcher& watcher = watchers_[which];
    if (watcher.pipe < 0) return false;
    bool changed = false, ended = false;
    char chunk[8192];
    for (int turn = 0; turn < 64; ++turn) {
        const ssize_t count = ::read(watcher.pipe, chunk, sizeof chunk);
        if (count > 0) {
            if (watcher.pending.size() + static_cast<std::size_t>(count) <= maxPendingBytes)
                watcher.pending.append(chunk, static_cast<std::size_t>(count));
            else
                watcher.pending = "\n";  // far too long: forget this one
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        ended = count == 0 || errno != EAGAIN;
        break;
    }
    for (std::size_t newline; (newline = watcher.pending.find('\n')) != std::string::npos;) {
        const std::string line = watcher.pending.substr(0, newline);
        watcher.pending.erase(0, newline + 1);
        if (which == 0) {
            std::string text = decodeHex(line);
            if (!text.empty() && text.size() <= static_cast<std::size_t>(Settings::get().clipboardMaxLength())) {
                addText(std::move(text));
                changed = true;
            }
        } else if (const std::size_t tab = line.find('\t'); tab != std::string::npos) {
            const std::string path = line.substr(0, tab);
            if (owned(path)) {
                addImage(path, std::atoll(line.c_str() + tab + 1));
                changed = true;
            }
        }
    }
    if (ended) {
        // wl-paste leaves when the compositor does; try again later, waiting longer each time.
        const auto now = Clock::now();
        if (now - watcher.started >= 30s) watcher.failures = 0;
        ++watcher.failures;
        stop(which);
        watcher.retryAt = now + std::min(std::chrono::seconds(1 << std::min(watcher.failures - 1, 5)), 30s);
        if (watcher.failures == 1) std::fprintf(stderr, "warning: clipboard watcher ended; trying again\n");
    }
    return changed;
}

bool Clipboard::collect() {
    bool changed = false;
    for (int which = 0; which < 2; ++which) {
        Watcher& watcher = watchers_[which];
        if (watcher.retryAt && Clock::now() >= *watcher.retryAt) start(which);
        changed |= drain(which);
    }
    if (dirty_) save();
    return changed;
}

void Clipboard::addText(std::string text) {
    text = sanitized(text);
    if (text.find_first_not_of(" \t\r\n") == std::string::npos) return;
    if (text.size() > static_cast<std::size_t>(Settings::get().clipboardMaxLength())) return;
    ClipEntry entry;
    entry.text = std::move(text);
    add(std::move(entry));
}

void Clipboard::addImage(const std::string& path, std::int64_t size) {
    ClipEntry entry;
    entry.image = true;
    entry.path = path;
    entry.size = size;
    add(std::move(entry));
}

void Clipboard::add(ClipEntry entry) {
    entry.time = nowMilliseconds();
    const std::string same = key(entry);
    std::erase_if(entries_, [&](const ClipEntry& other) { return key(other) == same; });
    entries_.insert(entries_.begin(), std::move(entry));
    trim();
    dirty_ = true;
}

void Clipboard::trim() {
    int images = 0;
    for (std::size_t i = 0; i < entries_.size();) {
        const bool tooMany = i >= static_cast<std::size_t>(Settings::get().clipboardMaxEntries()) ||
                             (entries_[i].image && ++images > Settings::get().clipboardMaxImages());
        if (!tooMany) {
            ++i;
            continue;
        }
        if (entries_[i].image && owned(entries_[i].path)) {
            // The same picture may be listed once only, so nothing else needs the file.
            std::error_code error;
            fs::remove(entries_[i].path, error);
        }
        entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(i));
    }
}

void Clipboard::remove(std::size_t index) {
    if (index >= entries_.size()) return;
    if (entries_[index].image && owned(entries_[index].path)) {
        std::error_code error;
        fs::remove(entries_[index].path, error);
    }
    entries_.erase(entries_.begin() + static_cast<std::ptrdiff_t>(index));
    save();
}

void Clipboard::clear() {
    for (const ClipEntry& entry : entries_) {
        if (entry.image && owned(entry.path)) {
            std::error_code error;
            fs::remove(entry.path, error);
        }
    }
    entries_.clear();
    save();
}

void Clipboard::load() {
    std::ifstream in(file_);
    if (!in) {
        importOld();
        return;
    }
    try {
        const Json json = Json::parse(in);
        if (!json.is_array()) return;
        for (const Json& item : json) {
            if (!item.is_object() || entries_.size() >= static_cast<std::size_t>(Settings::get().clipboardMaxEntries())) continue;
            ClipEntry entry;
            entry.time = item.value("time", std::int64_t{0});
            if (item.value("kind", "") == "image") {
                entry.image = true;
                entry.path = item.value("path", "");
                entry.size = item.value("size", std::int64_t{0});
                std::error_code error;
                if (!owned(entry.path) || !fs::exists(entry.path, error)) continue;
            } else {
                entry.text = sanitized(item.value("text", ""));
                if (entry.text.empty()) continue;
            }
            entries_.push_back(std::move(entry));
        }
    } catch (const std::exception&) {
        // A damaged file starts the history again.
    }
}

// The first time, take over what bar-new collected (its pictures are copied, not moved).
void Clipboard::importOld() {
    const std::string old = stateDirectory().substr(0, stateDirectory().size() - std::strlen("newshell")) + "bar-new/clipboard.json";
    std::ifstream in(old);
    if (!in) return;
    try {
        const Json json = Json::parse(in);
        if (!json.is_array()) return;
        for (const Json& item : json) {
            if (!item.is_object() || entries_.size() >= static_cast<std::size_t>(Settings::get().clipboardMaxEntries())) continue;
            ClipEntry entry;
            entry.time = item.value("time", std::int64_t{0});
            if (item.value("kind", "") == "image") {
                const std::string from = item.value("path", "");
                std::error_code error;
                if (from.empty() || !fs::is_regular_file(from, error) ||
                    fs::file_size(from, error) > maxImageBytes)
                    continue;
                fs::create_directories(imageDir_, error);
                fs::permissions(imageDir_, fs::perms::owner_all, error);
                const std::string to = imageDir_ + "/" + fs::path(from).filename().string();
                fs::copy_file(from, to, fs::copy_options::skip_existing, error);
                if (error) continue;
                entry.image = true;
                entry.path = to;
                entry.size = item.value("size", std::int64_t{0});
            } else {
                entry.text = sanitized(item.value("text", ""));
                if (entry.text.empty()) continue;
            }
            entries_.push_back(std::move(entry));
        }
    } catch (const std::exception&) {
    }
    if (!entries_.empty()) dirty_ = true;
    if (dirty_) save();
}

void Clipboard::save() {
    dirty_ = false;
    Json json = Json::array();
    for (const ClipEntry& entry : entries_) {
        if (entry.image)
            json.push_back({{"kind", "image"}, {"path", entry.path}, {"size", entry.size}, {"time", entry.time}});
        else
            json.push_back({{"kind", "text"}, {"text", entry.text}, {"time", entry.time}});
    }
    std::error_code error;
    const fs::path directory = fs::path(file_).parent_path();
    fs::create_directories(directory, error);
    const std::string temporary = file_ + ".tmp";
    // Only the user may read it.
    const int fd = open(temporary.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return;
    const std::string data = json.dump(-1, ' ', false, Json::error_handler_t::replace);
    bool ok = true;
    for (std::size_t done = 0; ok && done < data.size();) {
        const ssize_t count = ::write(fd, data.data() + done, data.size() - done);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) ok = false;
        else done += static_cast<std::size_t>(count);
    }
    close(fd);
    if (ok) fs::rename(temporary, file_, error);
    else fs::remove(temporary, error);
}
