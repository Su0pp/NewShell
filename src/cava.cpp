#include "cava.hpp"

#include <fcntl.h>
#include <signal.h>
#include <spawn.h>
#include <sys/mman.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <charconv>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>

namespace {

using namespace std::chrono_literals;

constexpr auto linger = 5s;        // how long an unused cava keeps running
constexpr auto settled = 10s;      // a run this long forgets earlier failures
constexpr int loudest = 1000;      // cava's value for a full bar
constexpr std::size_t longest = 4096;  // no honest line is longer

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

// cava's settings, in a file that only exists in memory. -1 on failure.
int settings() {
    const std::string text = std::format(
        "[general]\n"
        "bars = {}\n"
        "framerate = {}\n"
        "[output]\n"
        "method = raw\n"
        "raw_target = /dev/stdout\n"
        "data_format = ascii\n"
        "ascii_max_range = {}\n"
        "bar_delimiter = 59\n"  // ';'
        "frame_delimiter = 10\n",
        config::visualizerBars, config::visualizerRate, loudest);
    const int file = memfd_create("newshell-cava", MFD_CLOEXEC);
    if (file < 0) return -1;
    if (write(file, text.data(), text.size()) != static_cast<ssize_t>(text.size())) {
        close(file);
        return -1;
    }
    return file;
}

}  // namespace

Cava::Cava() {
    if (!config::visualizer) return;
    available_ = installed("cava");
    if (!available_) std::printf("cava is not installed: no visualizer\n");
}

Cava::~Cava() { stop(); }

void Cava::listen(bool wanted) {
    if (!available_ || wanted == wanted_) return;
    wanted_ = wanted;
    if (wanted) {
        stopAt_.reset();
        if (child_ < 0) {
            failures_ = 0;  // a fresh request gets a fresh, quick start
            start();
        }
    } else {
        startAt_.reset();
        if (child_ >= 0) stopAt_ = Clock::now() + linger;
    }
}

int Cava::timeout() const {
    const std::optional<Clock::time_point> next = startAt_ ? startAt_ : stopAt_;
    if (!next) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*next - Clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void Cava::update() {
    const auto now = Clock::now();
    if (stopAt_ && now >= *stopAt_) stop();
    if (startAt_ && now >= *startAt_) start();
}

void Cava::start() {
    startAt_.reset();
    started_ = Clock::now();

    const int config = settings();
    int ends[2] = {-1, -1};
    if (config < 0 || pipe2(ends, O_CLOEXEC) != 0) {
        if (config >= 0) close(config);
        failed(std::strerror(errno));
        return;
    }
    fcntl(ends[0], F_SETFL, O_NONBLOCK);  // only our end

    // cava gets nothing to read, our pipe to write to, its settings as
    // descriptor 3 and none of the shell's other files.
    posix_spawn_file_actions_t files;
    posix_spawn_file_actions_init(&files);
    posix_spawn_file_actions_addopen(&files, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
    posix_spawn_file_actions_adddup2(&files, ends[1], STDOUT_FILENO);
    posix_spawn_file_actions_adddup2(&files, config, 3);
    posix_spawn_file_actions_addclosefrom_np(&files, 4);

    // The shell ignores SIGPIPE. cava must not: it is how it notices that the
    // shell is gone.
    posix_spawnattr_t attributes;
    posix_spawnattr_init(&attributes);
    sigset_t defaults, none;
    sigemptyset(&defaults);
    sigaddset(&defaults, SIGPIPE);
    sigemptyset(&none);
    posix_spawnattr_setsigdefault(&attributes, &defaults);
    posix_spawnattr_setsigmask(&attributes, &none);
    posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGDEF | POSIX_SPAWN_SETSIGMASK);

    char program[] = "cava";
    char option[] = "-p";
    char file[] = "/proc/self/fd/3";
    char* const arguments[] = {program, option, file, nullptr};
    pid_t child = -1;
    const int error = posix_spawnp(&child, program, &files, &attributes, arguments, environ);

    posix_spawn_file_actions_destroy(&files);
    posix_spawnattr_destroy(&attributes);
    close(ends[1]);
    close(config);
    if (error != 0) {
        close(ends[0]);
        failed(std::strerror(error));
        return;
    }
    child_ = child;
    pipe_ = ends[0];
}

void Cava::stop() {
    stopAt_.reset();
    startAt_.reset();
    if (pipe_ >= 0) close(pipe_);
    pipe_ = -1;
    if (child_ >= 0) {
        // It holds nothing worth saving, and this way it cannot linger.
        kill(child_, SIGKILL);
        while (waitpid(child_, nullptr, 0) < 0 && errno == EINTR) {
        }
    }
    child_ = -1;
    pending_.clear();
    levels_.fill(0.0f);
}

void Cava::failed(const char* how) {
    if (Clock::now() - started_ >= settled) failures_ = 0;
    ++failures_;
    // 1, 2, 4, 8, 16, then every 30 seconds.
    const auto wait = std::min(std::chrono::seconds(1 << std::min(failures_ - 1, 5)),
                               std::chrono::seconds(30));
    // Only the first of a series is worth a line in the log.
    if (failures_ == 1) std::fprintf(stderr, "warning: cava: %s; trying again\n", how);
    if (wanted_) startAt_ = Clock::now() + wait;
}

bool Cava::read() {
    if (pipe_ < 0) return false;
    bool ended = false;
    // Bounded, so a program that never stops talking cannot hold the shell.
    char chunk[4096];
    for (int turn = 0; turn < 16; ++turn) {
        const ssize_t count = ::read(pipe_, chunk, sizeof chunk);
        if (count > 0) {
            pending_.append(chunk, static_cast<std::size_t>(count));
            continue;
        }
        if (count < 0 && errno == EINTR) continue;
        ended = count == 0 || errno != EAGAIN;
        break;
    }

    // Only the newest complete frame matters.
    Levels newest{};
    bool found = false;
    std::size_t end = pending_.rfind('\n');
    const std::size_t complete = end;
    while (end != std::string::npos && !found) {
        const std::size_t before = end == 0 ? std::string::npos : pending_.rfind('\n', end - 1);
        const std::size_t from = before == std::string::npos ? 0 : before + 1;
        found = parse(std::string_view(pending_).substr(from, end - from), newest);
        end = before;
    }
    if (complete != std::string::npos) pending_.erase(0, complete + 1);
    if (pending_.size() > longest) pending_.clear();

    // While nobody listens the bars stay as they were, and fade out like that.
    bool changed = false;
    if (found && wanted_ && newest != levels_) {
        levels_ = newest;
        changed = true;
    }
    if (ended) {
        const bool flat = std::ranges::all_of(levels_, [](float level) { return level == 0; });
        const bool wanted = wanted_;
        stop();
        if (wanted) failed("it stopped");
        changed = !flat;
    }
    return changed;
}

bool Cava::parse(std::string_view line, Levels& levels) {
    Levels read{};
    const char* at = line.data();
    const char* const end = at + line.size();
    for (float& level : read) {
        int value = 0;
        const auto [next, error] = std::from_chars(at, end, value);
        if (error != std::errc{} || value < 0 || next == end || *next != ';') return false;
        level = static_cast<float>(std::min(value, loudest)) / loudest;
        at = next + 1;
    }
    if (at != end) return false;
    levels = read;
    return true;
}
