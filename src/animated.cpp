#include "animated.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <signal.h>
#include <sys/prctl.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <sstream>

// Newer gdk-pixbuf marks its animation functions deprecated (the loaders behind them still work, and there is
// no replacement in the API that this code can use for both GIF and WebP), so the warning is silenced here only.
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

constexpr const char* marker = "NEWSHELL_WALLPAPER";

std::string lowerExtension(const std::string& path) {
    std::string extension = fs::path(path).extension().string();
    std::ranges::transform(extension, extension.begin(), [](unsigned char c) { return std::tolower(c); });
    return extension;
}

std::string logFile() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    return (state && *state ? std::string(state) : std::string(home ? home : "") + "/.local/state") + "/newshell/wallpaper-player.log";
}

std::string tailOf(const std::string& file, std::size_t bytes) {
    std::ifstream in(file, std::ios::binary | std::ios::ate);
    if (!in) return {};
    const std::streamoff size = in.tellg();
    in.seekg(size > static_cast<std::streamoff>(bytes) ? size - static_cast<std::streamoff>(bytes) : 0);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// The last non-empty line of a text, shortened.
std::string lastLine(const std::string& text) {
    std::istringstream in(text);
    std::string line, last;
    while (std::getline(in, line)) {
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (!line.empty()) last = line;
    }
    if (last.size() > 90) last = last.substr(0, 87) + "...";
    return last;
}

}  // namespace

Animated::Kind Animated::kindByName(const std::string& path) {
    const std::string extension = lowerExtension(path);
    if (extension == ".gif") return Kind::Gif;
    if (extension == ".webp") return Kind::Webp;
    for (const char* video : {".mp4", ".webm", ".mkv", ".mov", ".m4v", ".avi", ".ogv"}) {
        if (extension == video) return Kind::Video;
    }
    return Kind::None;
}

Animated::Kind Animated::kindOf(const std::string& path) {
    const Kind byName = kindByName(path);
    if (byName != Kind::Webp) return byName;
    GError* error = nullptr;
    GdkPixbufAnimation* animation = gdk_pixbuf_animation_new_from_file(path.c_str(), &error);
    if (error) g_error_free(error);
    if (!animation) return Kind::None;
    const bool still = gdk_pixbuf_animation_is_static_image(animation);
    g_object_unref(animation);
    return still ? Kind::None : Kind::Gif;
}

std::string Animated::posterFile(const std::string& path) {
    std::error_code error;
    const auto size = fs::file_size(path, error);
    const auto time = fs::last_write_time(path, error).time_since_epoch().count();
    const std::string key = path + '\0' + std::to_string(size) + '\0' + std::to_string(time);
    gchar* sum = g_compute_checksum_for_string(G_CHECKSUM_SHA1, key.c_str(), static_cast<gssize>(key.size()));
    const std::string name = sum ? sum : "";
    g_free(sum);
    const char* base = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    const std::string folder = (base && *base ? std::string(base) : std::string(home ? home : "") + "/.cache") + "/newshell/wallpaper-posters";
    return name.empty() ? "" : folder + "/" + name + ".png";
}

std::string Animated::makePoster(const std::string& path, Kind kind) {
    if (kind != Kind::Gif && kind != Kind::Video) return {};
    const std::string poster = posterFile(path);
    if (poster.empty()) return {};
    std::error_code error;
    if (fs::exists(poster, error)) return poster;
    // One at a time: the thumbnail makers, the colour finder and the player all ask for the same picture
    // when a video is chosen, and one run of ffmpeg is enough.
    static std::mutex making;
    const std::lock_guard lock(making);
    if (fs::exists(poster, error)) return poster;
    fs::create_directories(fs::path(poster).parent_path(), error);
    // Made under another name and moved into place, so that a half-written picture is never read.
    static std::atomic<unsigned> counter{0};
    const std::string temporary = poster.substr(0, poster.size() - 4) + "." + std::to_string(getpid()) + "." +
                                  std::to_string(counter++) + ".tmp.png";
    bool made = false;
    if (kind == Kind::Gif) {
        GError* gerror = nullptr;
        GdkPixbufAnimation* animation = gdk_pixbuf_animation_new_from_file(path.c_str(), &gerror);
        if (gerror) g_error_free(gerror);
        if (animation) {
            GdkPixbuf* first = gdk_pixbuf_animation_get_static_image(animation);
            if (first) {
                GdkPixbuf* shown = first;
                const int width = gdk_pixbuf_get_width(first);
                if (width > 2560) {
                    shown = gdk_pixbuf_scale_simple(first, 2560, std::max(1, gdk_pixbuf_get_height(first) * 2560 / width), GDK_INTERP_BILINEAR);
                }
                if (shown) made = gdk_pixbuf_save(shown, temporary.c_str(), "png", nullptr, "compression", "1", nullptr);
                if (shown && shown != first) g_object_unref(shown);
            }
            g_object_unref(animation);
        }
    } else {
        std::string ignored;
        // A second into the video usually shows more than the very first frame (often black); a short one has none there.
        for (const char* start : {"1", "0"}) {
            const int code = runTool({"ffmpeg", "-v", "error", "-y", "-ss", start, "-i", path, "-frames:v", "1", "-vf",
                                                      "scale='min(2560,iw)':-2", temporary},
                                                     30, &ignored);
            made = code == 0 && fs::exists(temporary, error);
            if (made) break;
            fs::remove(temporary, error);
            if (code == 127) break;  // no ffmpeg at all
        }
    }
    if (!made) {
        fs::remove(temporary, error);
        return {};
    }
    fs::rename(temporary, poster, error);
    if (error) {
        fs::remove(temporary, error);
        return fs::exists(poster) ? poster : std::string();
    }
    return poster;
}

Animated::Animated(std::function<void()> wake, std::function<void(const std::string&, const std::vector<std::string>&)> setStill)
    : wake_(std::move(wake)), setStill_(std::move(setStill)) {
    worker_ = std::thread([this] { run(); });
}

Animated::~Animated() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
        tasks_.clear();
    }
    wakeUp_.notify_all();
    if (worker_.joinable()) worker_.join();
    // The worker has left; whatever still runs goes with the shell.
    for (const auto& [output, pid] : videos_) terminate(pid);
    for (const auto& [output, pid] : swaybg_) terminate(pid);
    if (daemon_ > 0) {
        if (!awww_.empty()) {
            std::string ignored;
            runTool({awww_, "kill"}, 3, &ignored);
        }
        terminate(daemon_);
    }
}

void Animated::post(std::function<void()> task) {
    {
        const std::lock_guard lock(mutex_);
        if (stopping_) return;
        tasks_.push_back(std::move(task));
    }
    wakeUp_.notify_all();
}

void Animated::problem(const std::string& text) {
    std::fprintf(stderr, "wallpaper: %s\n", text.c_str());
    {
        const std::lock_guard lock(mutex_);
        problems_.push_back(text);
    }
    if (wake_) wake_();
}

std::string Animated::takeProblem() {
    const std::lock_guard lock(mutex_);
    if (problems_.empty()) return {};
    std::string text = std::move(problems_.front());
    problems_.erase(problems_.begin());
    return text;
}

void Animated::run() {
    while (true) {
        std::function<void()> task;
        {
            std::unique_lock lock(mutex_);
            // Between tasks, now and then, look for players that ended by themselves.
            wakeUp_.wait_for(lock, 3s, [this] { return stopping_ || !tasks_.empty(); });
            if (stopping_) return;
            if (!tasks_.empty()) {
                task = std::move(tasks_.front());
                tasks_.pop_front();
            }
        }
        if (task) task();
        else reapDead();
    }
}

void Animated::setPaused(bool paused) {
    const std::lock_guard lock(mutex_);
    if (paused_ == paused) return;
    paused_ = paused;
    for (const pid_t pid : pids_) kill(pid, paused ? SIGSTOP : SIGCONT);
}

// ---- Looking for the programs -----------------------------------------------------

std::string Animated::find(const std::vector<std::string>& names) const {
    const char* path = std::getenv("PATH");
    std::istringstream folders(path ? path : "/usr/bin:/bin");
    std::string folder;
    std::vector<std::string> directories;
    while (std::getline(folders, folder, ':')) directories.push_back(folder.empty() ? "." : folder);
    for (const std::string& name : names) {
        for (const std::string& directory : directories) {
            const std::string candidate = directory + "/" + name;
            if (access(candidate.c_str(), X_OK) == 0) {
                struct stat info {};
                if (stat(candidate.c_str(), &info) == 0 && S_ISREG(info.st_mode)) return name;
            }
        }
    }
    return {};
}

// Starts a program that is to keep running, with its words going to a log file. It is told to stop when
// the shell does (also when the shell is killed), and carries a mark by which a later shell can find it.
pid_t Animated::spawn(const std::vector<std::string>& argv, bool) {
    std::vector<std::string> environment;
    for (char** e = environ; e && *e; ++e) {
        if (std::strncmp(*e, marker, std::strlen(marker)) != 0) environment.emplace_back(*e);
    }
    environment.push_back(std::string(marker) + "=" + std::to_string(getpid()));
    std::vector<char*> args, env;
    for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    for (const std::string& e : environment) env.push_back(const_cast<char*>(e.c_str()));
    env.push_back(nullptr);
    const std::string log = logFile();
    std::error_code error;
    fs::create_directories(fs::path(log).parent_path(), error);
    const pid_t shell = getpid();
    const pid_t pid = fork();
    if (pid < 0) return -1;
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != shell) _exit(127);  // the shell is already gone
        const int out = open(log.c_str(), O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0600);
        const int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (null >= 0) dup2(null, STDIN_FILENO);
        if (out >= 0) {
            dup2(out, STDOUT_FILENO);
            dup2(out, STDERR_FILENO);
        }
        execvpe(args[0], args.data(), env.data());
        _exit(127);
    }
    return pid;
}

// Runs a short program to its end (or for `seconds`), collecting what it says.
int Animated::runTool(const std::vector<std::string>& argv, int seconds, std::string* output) {
    int pipes[2];
    if (pipe2(pipes, O_CLOEXEC) != 0) return -1;
    std::vector<char*> args;
    for (const std::string& a : argv) args.push_back(const_cast<char*>(a.c_str()));
    args.push_back(nullptr);
    const pid_t pid = fork();
    if (pid < 0) {
        close(pipes[0]);
        close(pipes[1]);
        return -1;
    }
    if (pid == 0) {
        const int null = open("/dev/null", O_RDONLY | O_CLOEXEC);
        if (null >= 0) dup2(null, STDIN_FILENO);
        dup2(pipes[1], STDOUT_FILENO);
        dup2(pipes[1], STDERR_FILENO);
        execvp(args[0], args.data());
        _exit(127);
    }
    close(pipes[1]);
    fcntl(pipes[0], F_SETFL, O_NONBLOCK);
    std::string text;
    int status = 0;
    bool done = false;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(seconds);
    while (!done) {
        char buffer[4096];
        ssize_t got;
        while ((got = read(pipes[0], buffer, sizeof buffer)) > 0) {
            if (text.size() < 65536) text.append(buffer, static_cast<std::size_t>(got));
        }
        const pid_t result = waitpid(pid, &status, WNOHANG);
        if (result == pid) {
            done = true;
            while ((got = read(pipes[0], buffer, sizeof buffer)) > 0) {
                if (text.size() < 65536) text.append(buffer, static_cast<std::size_t>(got));
            }
        } else if (std::chrono::steady_clock::now() > deadline) {
            kill(pid, SIGKILL);
            waitpid(pid, &status, 0);
            close(pipes[0]);
            if (output) *output = text + "\n(took too long)";
            return -2;
        } else {
            std::this_thread::sleep_for(15ms);
        }
    }
    close(pipes[0]);
    if (output) *output = text;
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

void Animated::terminate(pid_t pid) {
    if (pid <= 0) return;
    {
        const std::lock_guard lock(mutex_);
        pids_.erase(pid);
    }
    kill(pid, SIGCONT);
    kill(pid, SIGTERM);
    int status = 0;
    for (int i = 0; i < 60; ++i) {
        if (waitpid(pid, &status, WNOHANG) != 0) return;  // gone (or not ours any more)
        std::this_thread::sleep_for(20ms);
    }
    kill(pid, SIGKILL);
    waitpid(pid, &status, 0);
}

void Animated::reapDead() {
    std::vector<std::string> gone;
    for (auto it = videos_.begin(); it != videos_.end();) {
        int status = 0;
        if (waitpid(it->second, &status, WNOHANG) == it->second) {
            {
                const std::lock_guard lock(mutex_);
                pids_.erase(it->second);
            }
            gone.push_back(it->first);
            it = videos_.erase(it);
        } else {
            ++it;
        }
    }
    if (daemon_ > 0) {
        int status = 0;
        if (waitpid(daemon_, &status, WNOHANG) == daemon_) {
            {
                const std::lock_guard lock(mutex_);
                pids_.erase(daemon_);
            }
            daemon_ = 0;
            gifOutputs_.clear();
            gone.push_back("the GIF player");
        }
    }
    if (!gone.empty()) {
        const std::string said = lastLine(tailOf(logFile(), 600));
        problem("A wallpaper player stopped" + (said.empty() ? "" : ": " + said));
    }
}

std::vector<int> Animated::hyprpaperVersion() {
    static const std::vector<int> version = [] {
        std::string text;
        if (runTool({"hyprpaper", "--version"}, 3, &text) != 0) return std::vector<int>{};
        // "hyprpaper v0.8.4", perhaps with more words around it.
        for (std::size_t at = 0; at < text.size(); ++at) {
            if (!std::isdigit(static_cast<unsigned char>(text[at]))) continue;
            std::vector<int> parts;
            std::size_t i = at;
            while (i < text.size() && parts.size() < 3) {
                std::size_t end = i;
                while (end < text.size() && std::isdigit(static_cast<unsigned char>(text[end]))) ++end;
                if (end == i) break;
                parts.push_back(std::atoi(text.substr(i, end - i).c_str()));
                i = end;
                if (i < text.size() && text[i] == '.') ++i;
                else break;
            }
            if (parts.size() >= 2) {
                parts.resize(3);
                return parts;
            }
            at = i;
        }
        return std::vector<int>{};
    }();
    return version;
}

bool Animated::hyprpaperPlaysGifs() {
    const std::vector<int> v = hyprpaperVersion();
    if (v.size() != 3) return false;
    constexpr std::array<int, 3> below = {0, 8, 3};  // newer than this
    return std::lexicographical_compare(below.begin(), below.end(), v.begin(), v.end());
}

void Animated::killStale() {
    DIR* proc = opendir("/proc");
    if (!proc) return;
    while (const dirent* entry = readdir(proc)) {
        const std::string name = entry->d_name;
        if (name.empty() || name.find_first_not_of("0123456789") != std::string::npos) continue;
        const pid_t pid = static_cast<pid_t>(std::strtol(name.c_str(), nullptr, 10));
        if (pid == getpid()) continue;
        struct stat info {};
        const std::string base = "/proc/" + name;
        if (stat(base.c_str(), &info) != 0 || info.st_uid != geteuid()) continue;
        std::ifstream in(base + "/environ", std::ios::binary);
        const std::string environ_((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string wanted = std::string(marker) + "=";
        std::size_t at = 0;
        while (at < environ_.size()) {
            const std::size_t end = environ_.find('\0', at);
            const std::string_view entryText(environ_.data() + at, (end == std::string::npos ? environ_.size() : end) - at);
            if (entryText.starts_with(wanted)) {
                // Left behind only if the shell that started it is gone.
                const pid_t owner = static_cast<pid_t>(std::strtol(std::string(entryText.substr(wanted.size())).c_str(), nullptr, 10));
                if (owner > 0 && owner != getpid() && kill(owner, 0) != 0 && errno == ESRCH) {
                    kill(pid, SIGCONT);
                    kill(pid, SIGTERM);
                }
                break;
            }
            if (end == std::string::npos) break;
            at = end + 1;
        }
    }
    closedir(proc);
}

// ---- Video: mpvpaper ----------------------------------------------------------------

bool Animated::mpvSupports(const std::string& flag) {
    if (!mpvHelpRead_) {
        mpvHelpRead_ = true;
        runTool({"mpvpaper", "--help"}, 5, &mpvHelp_);
    }
    return mpvHelp_.find(flag) != std::string::npos;
}

void Animated::stopVideo(const std::string& output) {
    const auto found = videos_.find(output);
    if (found == videos_.end()) return;
    terminate(found->second);
    videos_.erase(found);
}

void Animated::play(Kind kind, const std::string& path, const std::vector<std::string>& outputs,
                    const std::map<std::string, std::string>& stills, const std::vector<std::string>& allOutputs,
                    const std::string& hwdec) {
    if (kind == Kind::None || outputs.empty()) return;
    used_ = true;
    if (kind == Kind::Video) post([=, this] { doPlayVideo(path, outputs, stills, hwdec); });
    else if (kind == Kind::Gif) post([=, this] { doPlayGif(path, outputs, stills, allOutputs); });
    else post([=, this] { doPlayWebp(path, outputs, stills, allOutputs); });
}

void Animated::stillShown(const std::string& path, const std::vector<std::string>& outputs) {
    post([=, this] { doStill(path, outputs); });
}

void Animated::doPlayVideo(const std::string& path, const std::vector<std::string>& outputs, const std::map<std::string, std::string>& stills,
                           const std::string& hwdec) {
    if (find({"mpvpaper"}).empty()) {
        problem("mpvpaper is not installed (video wallpapers need it)");
        return;
    }
    // The picture under the player (and what shows if it stops).
    std::map<std::string, std::string> shown = stills;
    const std::string poster = makePoster(path, Kind::Video);
    if (poster.empty()) {
        problem("No still picture could be made of the video (is ffmpeg installed?)");
    } else {
        putStill(poster, outputs);
        for (const std::string& output : outputs) shown[output] = poster;
    }
    // A GIF that was on one of these outputs makes room: awww shows the still picture there instead.
    std::vector<std::string> freed;
    for (const std::string& output : outputs) {
        if (gifOutputs_.erase(output) > 0) freed.push_back(output);
    }
    for (const std::string& output : freed) {
        const auto still = shown.find(output);
        if (still != shown.end() && daemonAlive() && !gifOutputs_.empty()) showOnDaemon({output}, still->second);
    }
    if (daemon_ > 0 && gifOutputs_.empty()) stopDaemon();

    std::string options = "no-audio loop panscan=1.0 hwdec=" + (hwdec.empty() ? std::string("auto-safe") : hwdec);
    for (const std::string& output : outputs) {
        stopVideo(output);
        std::vector<std::string> argv = {"mpvpaper"};
        // Pauses by itself while nothing of the wallpaper can be seen, and while a window is fullscreen.
        if (mpvSupports("--auto-pause")) argv.push_back("-p");
        if (mpvSupports("--auto-mode")) {
            argv.push_back("-a");
            argv.push_back("FULL");
        }
        argv.push_back("-o");
        argv.push_back(options);
        argv.push_back(output);
        argv.push_back(path);
        const pid_t pid = spawn(argv, true);
        if (pid <= 0) {
            problem("Could not start mpvpaper");
            continue;
        }
        // A player that cannot start (a bad file, an option it does not know) is gone within moments.
        bool died = false;
        for (int i = 0; i < 40 && !died; ++i) {
            std::this_thread::sleep_for(50ms);
            int status = 0;
            died = waitpid(pid, &status, WNOHANG) == pid;
        }
        if (died) {
            const std::string said = lastLine(tailOf(logFile(), 600));
            problem("mpvpaper could not play it" + (said.empty() ? "" : ": " + said));
            continue;
        }
        videos_[output] = pid;
        const std::lock_guard lock(mutex_);
        pids_.insert(pid);
        if (paused_) kill(pid, SIGSTOP);
    }
}

// ---- GIFs: awww ---------------------------------------------------------------------

bool Animated::daemonAlive() {
    if (daemon_ <= 0) return false;
    int status = 0;
    if (waitpid(daemon_, &status, WNOHANG) == daemon_) {
        {
            const std::lock_guard lock(mutex_);
            pids_.erase(daemon_);
        }
        daemon_ = 0;
        gifOutputs_.clear();
        return false;
    }
    return true;
}

void Animated::stopDaemon() {
    if (daemon_ <= 0) return;
    std::string ignored;
    kill(daemon_, SIGCONT);
    if (!awww_.empty()) runTool({awww_, "kill"}, 3, &ignored);
    terminate(daemon_);
    daemon_ = 0;
}

bool Animated::showOnDaemon(const std::vector<std::string>& outputs, const std::string& path, std::string* said) {
    std::string list;
    for (const std::string& output : outputs) list += (list.empty() ? "" : ",") + output;
    std::string text;
    int code = runTool({awww_, "img", "-o", list, "--transition-type", "none", path}, 120, &text);
    if (code != 0) {
        // A version without that transition name: the default one then.
        code = runTool({awww_, "img", "-o", list, path}, 120, &text);
    }
    if (said) *said = text;
    return code == 0;
}

bool Animated::ensureDaemon(const std::map<std::string, std::string>& stills, const std::vector<std::string>& allOutputs) {
    if (daemonAlive()) return true;
    awww_ = find({"awww", "swww"});
    if (awww_.empty()) {
        problem("awww is not installed (GIF wallpapers need it)");
        return false;
    }
    awwwDaemon_ = awww_ + "-daemon";
    if (find({awwwDaemon_}).empty()) {
        problem(awwwDaemon_ + " was not found next to " + awww_);
        return false;
    }
    daemon_ = spawn({awwwDaemon_}, true);
    if (daemon_ <= 0) {
        daemon_ = 0;
        problem("Could not start " + awwwDaemon_);
        return false;
    }
    // Ready when it answers.
    bool ready = false;
    for (int i = 0; i < 80 && !ready; ++i) {
        std::this_thread::sleep_for(50ms);
        int status = 0;
        if (waitpid(daemon_, &status, WNOHANG) == daemon_) {
            daemon_ = 0;
            const std::string said = lastLine(tailOf(logFile(), 600));
            problem(awwwDaemon_ + " stopped" + (said.empty() ? "" : ": " + said));
            return false;
        }
        std::string ignored;
        ready = runTool({awww_, "query"}, 3, &ignored) == 0;
    }
    if (!ready) {
        terminate(daemon_);
        daemon_ = 0;
        problem(awwwDaemon_ + " did not answer");
        return false;
    }
    {
        const std::lock_guard lock(mutex_);
        pids_.insert(daemon_);
        if (paused_) kill(daemon_, SIGSTOP);
    }
    // It covers every monitor from now on, so each one is given back its own still picture.
    for (const std::string& output : allOutputs) {
        const auto still = stills.find(output);
        if (still != stills.end()) showOnDaemon({output}, still->second);
    }
    return true;
}

void Animated::doPlayGif(const std::string& path, const std::vector<std::string>& outputs, const std::map<std::string, std::string>& stills,
                         const std::vector<std::string>& allOutputs) {
    std::map<std::string, std::string> shown = stills;
    const std::string poster = makePoster(path, Kind::Gif);
    if (!poster.empty()) {
        putStill(poster, outputs);
        for (const std::string& output : outputs) shown[output] = poster;
    }
    if (!ensureDaemon(shown, allOutputs)) return;
    for (const std::string& output : outputs) stopVideo(output);
    // The daemon may be stopped (by a pause, by being busy): it is unfrozen for the moment of the request.
    std::string said;
    if (!showOnDaemon(outputs, path, &said)) {
        problem(awww_ + " could not show it" + (lastLine(said).empty() ? "" : ": " + lastLine(said)));
        return;
    }
    for (const std::string& output : outputs) gifOutputs_.insert(output);
}

bool Animated::stillsBySwaybg() {
    const char* niri = std::getenv("NIRI_SOCKET");
    const char* hyprland = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    return niri && *niri && !(hyprland && *hyprland);
}

void Animated::putStill(const std::string& path, const std::vector<std::string>& outputs) {
    if (stillsBySwaybg()) doSwaybg(path, outputs);
    else if (setStill_) setStill_(path, outputs);
}

// One swaybg per output. The new one starts before the old one ends, so nothing flashes between.
void Animated::doSwaybg(const std::string& path, const std::vector<std::string>& outputs) {
    if (find({"swaybg"}).empty()) {
        problem("swaybg is not installed (still wallpapers on niri need it)");
        return;
    }
    for (const std::string& output : outputs) {
        const pid_t pid = spawn({"swaybg", "-o", output, "-i", path, "-m", "fill"}, true);
        if (pid <= 0) {
            problem("Could not start swaybg");
            continue;
        }
        std::this_thread::sleep_for(150ms);
        const auto old = swaybg_.find(output);
        if (old != swaybg_.end()) terminate(old->second);
        swaybg_[output] = pid;
    }
}

void Animated::doStill(const std::string& path, const std::vector<std::string>& outputs) {
    // A moving wallpaper that was put on later than the caller's own call to hyprpaper comes with its own
    // still picture; the choice made last is put back.
    if (used_ || stillsBySwaybg()) putStill(path, outputs);
    for (const std::string& output : outputs) stopVideo(output);
    if (!daemonAlive()) return;
    std::vector<std::string> mine;
    for (const std::string& output : outputs) {
        if (gifOutputs_.erase(output) > 0) mine.push_back(output);
    }
    // With no GIF left the daemon is stopped, and the picture hyprpaper holds shows. Otherwise awww shows it
    // where it covered the output.
    if (gifOutputs_.empty()) stopDaemon();
    else if (!mine.empty()) showOnDaemon(mine, path);
}

void Animated::doPlayWebp(const std::string& path, const std::vector<std::string>& outputs, const std::map<std::string, std::string>& stills,
                          const std::vector<std::string>& allOutputs) {
    if (kindOf(path) == Kind::Gif) {
        doPlayGif(path, outputs, stills, allOutputs);
    } else {
        // Not moving: an ordinary picture.
        putStill(path, outputs);
        doStill(path, outputs);
    }
}

#pragma GCC diagnostic pop
