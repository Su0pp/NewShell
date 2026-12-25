#include "system.hpp"

#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <string_view>

extern char** environ;

namespace sys {

namespace {

std::string plural(long count, const char* word) {
    return std::to_string(count) + " " + word + (count == 1 ? "" : "s");
}

// Starts a program without waiting. Returns its pid or -1.
pid_t start(const std::vector<std::string>& command, bool quiet, const char* logFile = nullptr) {
    if (command.empty()) return -1;
    std::vector<char*> argv;
    for (const std::string& part : command) argv.push_back(const_cast<char*>(part.c_str()));
    argv.push_back(nullptr);

    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    if (quiet) {
        posix_spawn_file_actions_addopen(&actions, STDIN_FILENO, "/dev/null", O_RDONLY, 0);
        if (logFile) {
            // What the program says goes to a file, to say why when it ends.
            posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, logFile, O_WRONLY | O_CREAT | O_TRUNC, 0600);
            posix_spawn_file_actions_adddup2(&actions, STDOUT_FILENO, STDERR_FILENO);
        } else {
            posix_spawn_file_actions_addopen(&actions, STDOUT_FILENO, "/dev/null", O_WRONLY, 0);
            posix_spawn_file_actions_addopen(&actions, STDERR_FILENO, "/dev/null", O_WRONLY, 0);
        }
    }
    pid_t pid = -1;
    const int error = posix_spawnp(&pid, argv[0], &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    return error == 0 ? pid : -1;
}

std::filesystem::path backlightDevice() {
    namespace fs = std::filesystem;
    std::error_code error;
    // The folder can be changed for tests, which have no screen to dim.
    const char* root = std::getenv("NEWSHELL_BACKLIGHT_DIR");
    for (const auto& entry : fs::directory_iterator(root ? root : "/sys/class/backlight", error)) {
        if (fs::exists(entry.path() / "brightness", error) &&
            fs::exists(entry.path() / "max_brightness", error))
            return entry.path();
    }
    return {};
}

bool readNumber(const std::filesystem::path& path, double& value) {
    std::ifstream file(path);
    return static_cast<bool>(file >> value);
}

}  // namespace

std::string userName() {
    if (const char* user = std::getenv("USER"); user && *user) return user;
    if (const passwd* entry = getpwuid(getuid())) return entry->pw_name;
    return "user";
}

std::string uptimeText() {
    std::ifstream file("/proc/uptime");
    double seconds = 0;
    if (!(file >> seconds)) return {};
    const long minutes = static_cast<long>(seconds / 60);
    const long days = minutes / 1440, hours = minutes / 60 % 24, rest = minutes % 60;
    std::string text = "up ";
    std::vector<std::string> parts;
    if (days > 0) parts.push_back(plural(days, "day"));
    if (hours > 0) parts.push_back(plural(hours, "hour"));
    if (rest > 0 || parts.empty()) parts.push_back(plural(rest, "minute"));
    for (std::size_t i = 0; i < parts.size(); ++i) text += (i ? ", " : "") + parts[i];
    return text;
}

void spawn(const std::vector<std::string>& command) {
    if (command.empty()) return;
    // A shell starts it in the background and exits at once, so the program's
    // parent is init and it never becomes a zombie of ours.
    std::vector<std::string> shell = {"sh", "-c", "\"$@\" </dev/null >/dev/null 2>&1 &", "sh"};
    shell.insert(shell.end(), command.begin(), command.end());
    const pid_t child = start(shell, false);
    if (child < 0) return;
    int status = 0;
    waitpid(child, &status, 0);
}

Backlight readBacklight() {
    const std::filesystem::path device = backlightDevice();
    Backlight result;
    double now = 0, most = 0;
    if (device.empty() || !readNumber(device / "brightness", now) ||
        !readNumber(device / "max_brightness", most) || most <= 0)
        return result;
    result.available = true;
    result.value = static_cast<float>(std::clamp(now / most, 0.0, 1.0));
    return result;
}

Battery readBattery() {
    namespace fs = std::filesystem;
    Battery result;
    std::error_code error;
    // NEWSHELL_POWER_SUPPLY stands in for the folder in tests.
    const char* folder = std::getenv("NEWSHELL_POWER_SUPPLY");
    double total = 0;
    int count = 0;
    for (const auto& entry : fs::directory_iterator(folder ? folder : "/sys/class/power_supply", error)) {
        std::string kind;
        if (std::ifstream file(entry.path() / "type"); !(file >> kind) || kind != "Battery") continue;
        // A headset, a mouse or a gamepad shows up here too, with "Device" as its scope. Only the
        // machine's own battery counts, as with UPower's display device.
        std::string scope;
        if (std::ifstream file(entry.path() / "scope"); file >> scope && scope != "System") continue;
        double capacity = 0;
        if (!readNumber(entry.path() / "capacity", capacity)) continue;
        total += capacity;
        ++count;
        std::string status;
        if (std::ifstream file(entry.path() / "status"); file >> status)
            result.charging = result.charging || status == "Charging" || status == "Full";
    }
    if (count > 0) {
        result.available = true;
        result.percent = std::clamp(static_cast<int>(std::lround(total / count)), 0, 100);
    }
    return result;
}

void setBacklight(float value) {
    value = std::clamp(value, 0.01f, 1.0f);
    spawn({"brightnessctl", "-q", "-c", "backlight", "set",
           std::to_string(static_cast<int>(std::lround(value * 100))) + "%"});
}

pid_t runningHyprsunset() {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/proc", error)) {
        const std::string name = entry.path().filename().string();
        if (name.empty() || !std::isdigit(static_cast<unsigned char>(name[0]))) continue;
        std::ifstream comm(entry.path() / "comm");
        std::string text;
        if (std::getline(comm, text) && text == "hyprsunset") return static_cast<pid_t>(std::atol(name.c_str()));
    }
    return -1;
}

NightMode::~NightMode() { stop(); }

void NightMode::stop() {
    if (external_) {
        // Back to the plain colours: the hyprsunset that was running is not ours to end.
        spawn({"hyprctl", "hyprsunset", "identity"});
        external_ = false;
    }
    if (pid_ > 0) {
        kill(pid_, SIGTERM);
        int status = 0;
        waitpid(pid_, &status, 0);
    }
    pid_ = -1;
    if (pidfd_ >= 0) close(pidfd_);
    pidfd_ = -1;
}

bool NightMode::set(bool on, int kelvin) {
    if (!on) {
        stop();
        return true;
    }
    if (pid_ > 0 || external_) return true;
    kelvin_ = kelvin;
    // hyprsunset needs Hyprland; on niri gammastep warms the colours through wlr-gamma-control.
    // It keeps running, since the colours go back when it ends.
    const char* instance = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    const char* niri = std::getenv("NIRI_SOCKET");
    if (niri && *niri && !(instance && *instance)) {
        pid_ = start({"gammastep", "-m", "wayland", "-P", "-O", std::to_string(kelvin)}, true, logPath().c_str());
        if (pid_ > 0) pidfd_ = static_cast<int>(syscall(SYS_pidfd_open, pid_, 0));
        if (pid_ > 0 && pidfd_ < 0) stop();
        return pid_ > 0;
    }
    // A hyprsunset is running already, say from the Hyprland config: a second one would end with
    // "a CTM manager is already running", so that one is asked instead.
    if (runningHyprsunset() > 0) {
        spawn({"hyprctl", "hyprsunset", "temperature", std::to_string(kelvin)});
        external_ = true;
        return true;
    }
    pid_ = start({"hyprsunset", "-t", std::to_string(kelvin)}, true, logPath().c_str());
    if (pid_ > 0) pidfd_ = static_cast<int>(syscall(SYS_pidfd_open, pid_, 0));
    if (pid_ > 0 && pidfd_ < 0) stop();  // cannot tell when it ends: do not run it
    return pid_ > 0;
}

void NightMode::retune(int kelvin) {
    if (external_) {
        spawn({"hyprctl", "hyprsunset", "temperature", std::to_string(kelvin)});
        kelvin_ = kelvin;
    } else if (pid_ > 0) {
        stop();
        set(true, kelvin);
    }
}

std::string NightMode::logPath() {
    namespace fs = std::filesystem;
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    const fs::path folder = fs::path(state && *state ? state : std::string(home ? home : "") + "/.local/state") / "newshell";
    std::error_code error;
    fs::create_directories(folder, error);
    return (folder / "hyprsunset.log").string();
}

// The last lines hyprsunset wrote, for the message that says why it ended.
std::string NightMode::lastWords() const {
    std::ifstream file(logPath());
    std::vector<std::string> lines;
    for (std::string line; std::getline(file, line);) {
        if (!line.empty()) lines.push_back(line);
    }
    std::string out;
    for (std::size_t i = lines.size() > 3 ? lines.size() - 3 : 0; i < lines.size(); ++i)
        out += (out.empty() ? "" : " | ") + lines[i];
    return out;
}

bool NightMode::collect() {
    if (pid_ <= 0) return false;
    int status = 0;
    if (waitpid(pid_, &status, WNOHANG) == 0) return false;
    const std::string said = lastWords();
    std::fprintf(stderr, "night mode: hyprsunset ended by itself%s%s\n", WIFEXITED(status) ? (" (exit " + std::to_string(WEXITSTATUS(status)) + ")").c_str() : (WIFSIGNALED(status) ? (" (signal " + std::to_string(WTERMSIG(status)) + ")").c_str() : ""),
                 said.empty() ? "" : (": " + said).c_str());
    pid_ = -1;
    if (pidfd_ >= 0) close(pidfd_);
    pidfd_ = -1;
    return true;
}

void logout() {
    // Ask the compositor to exit cleanly; loginctl alone can leave it running.
    spawn({"sh", "-c",
           "if command -v uwsm >/dev/null 2>&1 && uwsm check is-active >/dev/null 2>&1; then "
           "uwsm stop; exit; fi; "
           "if [ -n \"$NIRI_SOCKET\" ]; then niri msg action quit --skip-confirmation >/dev/null 2>&1; else "
           "hyprctl dispatch 'hl.dsp.exit()' >/dev/null 2>&1; hyprctl dispatch exit >/dev/null 2>&1; fi; sleep 3; loginctl terminate-session \"$XDG_SESSION_ID\""});
}
void reboot() { spawn({"systemctl", "reboot"}); }
void suspend() { spawn({"systemctl", "suspend"}); }
void powerOff() { spawn({"systemctl", "poweroff"}); }
void lock() { spawn({"loginctl", "lock-session"}); }

}  // namespace sys
