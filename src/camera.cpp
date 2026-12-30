#include "camera.hpp"

#include <dirent.h>
#include <fcntl.h>
#include <poll.h>
#include <sys/eventfd.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <map>
#include <set>
#include <string_view>
#include <system_error>

#include "programname.hpp"

namespace {

std::string deviceFolder() {
    const char* other = std::getenv("NEWSHELL_DEV_DIR");  // for tests
    return other && *other ? other : "/dev";
}

bool cameraName(std::string_view name) {
    return name.size() > 5 && name.starts_with("video") && std::ranges::all_of(name.substr(5), [](char c) { return c >= '0' && c <= '9'; });
}

// One that a program makes (a virtual camera) shows no room.
bool virtualCamera(const std::string& name) {
    char target[1024];
    const ssize_t length = readlink(("/sys/class/video4linux/" + name).c_str(), target, sizeof target);
    return length > 0 && std::string_view(target, static_cast<std::size_t>(length)).find("/virtual/") != std::string_view::npos;
}

std::string programOf(int pid) {
    const std::string base = "/proc/" + std::to_string(pid);
    char target[4096];
    const ssize_t length = readlink((base + "/exe").c_str(), target, sizeof target);
    if (length <= 0) return "";
    std::string path(target, static_cast<std::size_t>(length));
    if (path.ends_with(" (deleted)")) path.resize(path.size() - 10);
    return programName(path.substr(path.rfind('/') + 1));
}

// The processes (of ours; others cannot be looked into) that hold one of these files.
std::vector<Cameras::User> holders(const std::set<std::string>& paths) {
    std::vector<Cameras::User> users;
    DIR* processes = paths.empty() ? nullptr : opendir("/proc");
    if (!processes) return users;
    while (const dirent* process = readdir(processes)) {
        const int pid = std::atoi(process->d_name);
        if (pid <= 0) continue;
        const std::string folder = "/proc/" + std::to_string(pid) + "/fd";
        DIR* files = opendir(folder.c_str());
        if (!files) continue;
        bool holds = false;
        while (const dirent* file = holds ? nullptr : readdir(files)) {
            if (file->d_name[0] == '.') continue;
            char target[512];
            const ssize_t length = readlinkat(dirfd(files), file->d_name, target, sizeof target);
            holds = length > 0 && paths.contains(std::string(target, static_cast<std::size_t>(length)));
        }
        closedir(files);
        if (holds) users.push_back({pid, programOf(pid)});
    }
    closedir(processes);
    return users;
}

}  // namespace

Cameras::Cameras() {
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    stop_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_ < 0 || stop_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    thread_ = std::thread([this] { work(); });
}

Cameras::~Cameras() {
    const std::uint64_t one = 1;
    [[maybe_unused]] const ssize_t written = write(stop_, &one, sizeof one);
    if (thread_.joinable()) thread_.join();
    close(event_);
    close(stop_);
}

bool Cameras::collect() {
    std::uint64_t counter = 0;
    while (::read(event_, &counter, sizeof counter) < 0 && errno == EINTR) {}
    const std::lock_guard lock(mutex_);
    if (latest_ == users_) return false;
    users_ = latest_;
    return true;
}

void Cameras::work() {
    const std::string folder = deviceFolder();
    const int notify = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (notify < 0) return;
    const int plugged = inotify_add_watch(notify, folder.c_str(), IN_CREATE | IN_ATTRIB | IN_ONLYDIR);
    std::map<int, std::string> cameras;  // by watch
    const auto add = [&](const std::string& name) {
        if (!cameraName(name) || virtualCamera(name)) return;
        const int watch = inotify_add_watch(notify, (folder + "/" + name).c_str(), IN_OPEN | IN_CLOSE);
        if (watch >= 0) cameras[watch] = folder + "/" + name;
    };
    if (DIR* list = opendir(folder.c_str())) {
        while (const dirent* item = readdir(list)) add(item->d_name);
        closedir(list);
    }
    // Programs open every camera for a moment to see what there is; only one that stays open is being used.
    int wait = cameras.empty() ? -1 : 0;
    for (;;) {
        pollfd fds[] = {{notify, POLLIN, 0}, {stop_, POLLIN, 0}};
        const int count = poll(fds, 2, wait);
        if (count < 0 && errno != EINTR) break;
        if (fds[1].revents) break;
        if (count == 0) {
            wait = -1;
            std::set<std::string> paths;
            for (const auto& [watch, path] : cameras) paths.insert(path);
            std::vector<User> users = holders(paths);
            {
                const std::lock_guard lock(mutex_);
                latest_ = std::move(users);
            }
            const std::uint64_t one = 1;
            [[maybe_unused]] const ssize_t written = write(event_, &one, sizeof one);
            continue;
        }
        alignas(inotify_event) char buffer[8192];
        ssize_t length = 0;
        while ((length = read(notify, buffer, sizeof buffer)) > 0) {
            for (ssize_t at = 0; at < length;) {
                const auto* event = reinterpret_cast<const inotify_event*>(buffer + at);
                at += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
                if (event->wd == plugged) {
                    // Udev sets the rights a moment after it made the file: that is an IN_ATTRIB.
                    if (event->len) add(event->name);
                    if (event->len && cameraName(event->name)) wait = 700;
                    continue;
                }
                if (event->mask & IN_IGNORED) cameras.erase(event->wd);  // unplugged
                // Leaving shows sooner than coming.
                wait = event->mask & (IN_CLOSE | IN_IGNORED) ? 150 : 700;
            }
        }
    }
    close(notify);
}
