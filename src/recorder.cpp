#include "recorder.hpp"

#include <dirent.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <sstream>

#include "desktop.hpp"
#include "programname.hpp"

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

// The names a recorder shows in /proc/<pid>/comm, which cuts them to 15 characters.
constexpr const char* recorderNames[] = {"wf-recorder", "wl-screenrec", "gpu-screen-recorder"};

bool installed(const std::string& program) {
    const char* path = std::getenv("PATH");
    std::stringstream stream(path ? path : "/usr/bin:/usr/local/bin");
    std::string directory;
    while (std::getline(stream, directory, ':')) {
        if (directory.empty()) continue;
        if (access((directory + "/" + program).c_str(), X_OK) == 0) return true;
    }
    return false;
}

constexpr const char* flatpakId = "com.dec05eba.gpu_screen_recorder";

// The Flatpak of GPU Screen Recorder, installed for the user or system-wide.
bool flatpakInstalled() {
    const char* home = std::getenv("HOME");
    const char* data = std::getenv("XDG_DATA_HOME");
    const std::string user = (data && *data ? std::string(data) : std::string(home && *home ? home : "") + "/.local/share") +
                             "/flatpak/app/" + flatpakId;
    std::error_code code;
    return fs::exists(user, code) || fs::exists(std::string("/var/lib/flatpak/app/") + flatpakId, code);
}

std::string cacheLog() {
    const char* cache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    return (cache && *cache ? std::string(cache) : std::string(home && *home ? home : "/tmp") + "/.cache") +
           "/newshell/recorder.log";
}

std::string stamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char text[40];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M-%S", &local);
    return text;
}

// The start time (in clock ticks since boot) and the state of a process; false if it is gone.
bool processInfo(int pid, std::uint64_t& startTicks, char& state) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/stat");
    std::string line;
    if (!std::getline(in, line)) return false;
    // "pid (comm) S ...": the name may hold spaces and brackets, so count from the last ')'.
    const std::size_t close = line.rfind(')');
    if (close == std::string::npos || close + 2 >= line.size()) return false;
    std::istringstream rest(line.substr(close + 2));
    std::string field;
    state = '?';
    for (int index = 3; rest >> field; ++index) {
        if (index == 3) state = field.empty() ? '?' : field[0];
        if (index == 22) {
            startTicks = std::strtoull(field.c_str(), nullptr, 10);
            return true;
        }
    }
    return false;
}

std::vector<std::string> commandLine(int pid) {
    std::ifstream in("/proc/" + std::to_string(pid) + "/cmdline", std::ios::binary);
    std::string all((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<std::string> parts;
    std::size_t start = 0;
    while (start < all.size()) {
        const std::size_t end = all.find('\0', start);
        parts.push_back(all.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) break;
        start = end + 1;
    }
    return parts;
}

double uptimeSeconds() {
    std::ifstream in("/proc/uptime");
    double up = 0;
    in >> up;
    return up;
}

std::string lastLines(const std::string& file, int count) {
    std::ifstream in(file);
    std::vector<std::string> lines;
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty()) lines.push_back(line);
    }
    std::string out;
    for (std::size_t i = lines.size() > static_cast<std::size_t>(count) ? lines.size() - static_cast<std::size_t>(count) : 0;
         i < lines.size(); ++i)
        out += (out.empty() ? "" : "\n") + lines[i];
    return out;
}

}  // namespace

Recorder::Recorder() {
    if (find()) nextLook_ = Clock::now() + 1s;
}

std::string Recorder::choose(int preference) {
    static const char* const named[] = {"", "gpu-screen-recorder", "wl-screenrec", "wf-recorder", "flatpak-gsr"};
    const auto have = [](const std::string& program) {
        return program == "flatpak-gsr" ? installed("flatpak") && flatpakInstalled() : installed(program);
    };
    if (preference >= 1 && preference <= 4 && have(named[preference])) return named[preference];
    for (const char* program : {"wf-recorder", "wl-screenrec", "gpu-screen-recorder", "flatpak-gsr"})
        if (have(program)) return program;
    return {};
}

std::string Recorder::folder() {
    if (const char* chosen = std::getenv("NEWSHELL_RECORDINGS"); chosen && *chosen) return chosen;
    const char* home = std::getenv("HOME");
    return std::string(home && *home ? home : "/tmp") + "/Videos/Recordings";
}

std::string Recorder::format(int seconds) {
    seconds = std::max(0, seconds);
    if (seconds >= 3600) return std::format("{}:{:02}:{:02}", seconds / 3600, seconds / 60 % 60, seconds % 60);
    return std::format("{}:{:02}", seconds / 60, seconds % 60);
}

bool Recorder::find() {
    DIR* proc = opendir("/proc");
    if (!proc) return false;
    int found = 0;
    while (const dirent* entry = readdir(proc)) {
        const int pid = std::atoi(entry->d_name);
        if (pid <= 0) continue;
        std::ifstream in(std::string("/proc/") + entry->d_name + "/comm");
        std::string name;
        std::getline(in, name);
        if (std::ranges::none_of(recorderNames, [&](const char* wanted) { return isProgram(name, wanted); })) continue;
        std::uint64_t ticks = 0;
        char state = '?';
        if (!processInfo(pid, ticks, state) || state == 'Z') continue;
        // When this one is meant, only the process that has its file name counts.
        if (!path_.empty()) {
            const std::vector<std::string> arguments = commandLine(pid);
            if (std::ranges::find(arguments, path_) == arguments.end()) continue;
        }
        found = pid;
        startTicks_ = ticks;
        break;
    }
    closedir(proc);
    if (found == 0) return false;
    pid_ = found;
    starting_ = false;
    if (path_.empty()) {
        // Started by someone else: take the file name from its arguments.
        const std::vector<std::string> arguments = commandLine(pid_);
        for (std::size_t i = 0; i + 1 < arguments.size(); ++i)
            if (arguments[i] == "-f" || arguments[i] == "-o" || arguments[i] == "--file") {
                if (arguments[i + 1].find('/') != std::string::npos) path_ = arguments[i + 1];
            }
    }
    return true;
}

bool Recorder::look() {
    if (!active() && !ending_ && find()) nextLook_ = Clock::now() + 1s;
    return active();
}

bool Recorder::alive() const {
    if (pid_ <= 0) return false;
    std::uint64_t ticks = 0;
    char state = '?';
    if (!processInfo(pid_, ticks, state)) return false;
    return state != 'Z' && ticks == startTicks_;  // another process with the same number is not it
}

int Recorder::seconds() const {
    if (pid_ <= 0) return ending_ ? lastSeconds_ : 0;
    const double elapsed = uptimeSeconds() - static_cast<double>(startTicks_) / static_cast<double>(sysconf(_SC_CLK_TCK));
    return std::max(0, static_cast<int>(std::floor(elapsed)));
}

std::string Recorder::start(const std::string& recorder, const std::string& output, std::optional<Rect> area,
                            bool desktopAudio, bool microphone) {
    if (recorder.empty()) return "Install wf-recorder, wl-screenrec or gpu-screen-recorder (also as a Flatpak)";
    if (active()) return "Already recording";
    std::error_code code;
    fs::create_directories(folder(), code);
    fs::create_directories(fs::path(cacheLog()).parent_path(), code);
    path_ = folder() + "/Recording_" + stamp() + ".mp4";
    ended_.reset();
    ending_ = false;

    std::string geometry;
    std::string region;
    if (area) {
        const int x = static_cast<int>(std::lround(area->x)), y = static_cast<int>(std::lround(area->y));
        // An odd size does not encode: video wants even sides.
        const int w = static_cast<int>(std::lround(area->width)) & ~1, h = static_cast<int>(std::lround(area->height)) & ~1;
        geometry = std::format("{},{} {}x{}", x, y, std::max(2, w), std::max(2, h));
        region = std::format("{}x{}+{}+{}", std::max(2, w), std::max(2, h), x, y);
    }
    // The script gets everything as arguments, so nothing in a name or a path can be taken as shell code.
    static const char* script = R"sh(file="$1"; program="$2"; geometry="$3"; output="$4"; log="$5"; desktop="$6"; mic="$7"; region="$8"
exec 2>"$log"
sink=""
if [ "$desktop" = 1 ]; then sink="$(pactl get-default-sink 2>/dev/null)"; if [ -n "$sink" ]; then sink="$sink.monitor"; fi; fi
case "$program" in
wf-recorder)
  audio=""
  if [ -n "$sink" ]; then audio="--audio=$sink"; elif [ "$mic" = 1 ]; then audio="--audio"; fi
  if [ -n "$geometry" ]; then exec wf-recorder $audio -g "$geometry" -f "$file"; else exec wf-recorder $audio -o "$output" -f "$file"; fi ;;
wl-screenrec)
  audio=""
  if [ -n "$sink" ]; then audio="--audio --audio-device $sink"; elif [ "$mic" = 1 ]; then audio="--audio"; fi
  if [ -n "$geometry" ]; then exec wl-screenrec $audio -g "$geometry" -f "$file"; else exec wl-screenrec $audio -o "$output" -f "$file"; fi ;;
gpu-screen-recorder|flatpak-gsr)
  if [ "$program" = flatpak-gsr ]; then
    # The sandbox may not see the folder the video goes to: allow it for this run.
    set -- flatpak run "--filesystem=$(dirname "$file")" --command=gpu-screen-recorder com.dec05eba.gpu_screen_recorder
  else
    set -- gpu-screen-recorder
  fi
  sources=""
  if [ "$desktop" = 1 ]; then sources="default_output"; fi
  if [ "$mic" = 1 ]; then sources="${sources:+$sources|}default_input"; fi
  if [ -n "$region" ]; then set -- "$@" -w region -region "$region"; else set -- "$@" -w "$output"; fi
  set -- "$@" -f 60 -fallback-cpu-encoding yes
  if [ -n "$sources" ]; then set -- "$@" -a "$sources"; fi
  exec "$@" -o "$file" ;;
esac)sh";
    if (!launchCommand({"sh", "-c", script, "sh", path_, recorder, geometry, output, cacheLog(), desktopAudio ? "1" : "0",
                        microphone ? "1" : "0", region})) {
        path_.clear();
        return "Could not start " + recorder;
    }
    starting_ = true;
    // The Flatpak can wait for a password before it begins.
    startGrace_ = recorder == "flatpak-gsr" ? 30s : 4s;
    startedAt_ = Clock::now();
    nextLook_ = startedAt_ + 400ms;
    return {};
}

void Recorder::stop() {
    if (pid_ > 0 && alive()) kill(pid_, SIGINT);
    nextLook_ = Clock::now() + 200ms;
}

int Recorder::timeout() const {
    if (!active() && !ending_) return -1;
    const auto next = ending_ ? endingAt_ : nextLook_;
    return std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(next - Clock::now()).count()));
}

bool Recorder::tick() {
    const auto now = Clock::now();
    if (!active() && !ending_) return false;
    if (ending_) {
        if (now < endingAt_) return false;
        // The recorder closed its file a moment ago.
        Ended ended;
        ended.path = path_;
        ended.seconds = lastSeconds_;
        struct stat info{};
        ended.ok = !path_.empty() && stat(path_.c_str(), &info) == 0 && info.st_size > 0;
        if (!ended.ok) ended.log = lastLines(cacheLog(), 6);
        ended_ = ended;
        ending_ = false;
        path_.clear();
        return true;
    }
    if (now < nextLook_) return false;
    nextLook_ = now + 1s;
    if (starting_) {
        if (find()) return true;
        if (now - startedAt_ > startGrace_) {
            // It never appeared: it ended at once.
            starting_ = false;
            lastSeconds_ = 0;
            ending_ = true;
            endingAt_ = now;
            return false;
        }
        nextLook_ = now + 300ms;
        return false;
    }
    if (pid_ > 0 && !alive()) {
        pid_ = 0;
        ending_ = true;
        endingAt_ = now + 900ms;
        return true;
    }
    lastSeconds_ = seconds();
    const bool changed = lastSeconds_ != shownSeconds_;
    shownSeconds_ = lastSeconds_;
    return changed;
}

std::optional<Recorder::Ended> Recorder::takeEnded() { return std::exchange(ended_, std::nullopt); }
