#include "gamehold.hpp"

#include <sys/epoll.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>

GameHold::GameHold() : epoll_(epoll_create1(EPOLL_CLOEXEC)) {}

GameHold::~GameHold() {
    for (const Held& held : held_) close(held.fd);
    if (epoll_ >= 0) close(epoll_);
}

void GameHold::add(pid_t pid) {
    if (pid <= 1 || epoll_ < 0) return;
    if (std::any_of(held_.begin(), held_.end(), [&](const Held& held) { return held.pid == pid; })) return;
    // A pidfd stays with this very process, also when its number is given to another one later.
    const int fd = static_cast<int>(syscall(SYS_pidfd_open, pid, 0));  // close-on-exec by itself
    if (fd < 0) return;                                                // already gone
    epoll_event event{};
    event.events = EPOLLIN;
    event.data.fd = fd;
    if (epoll_ctl(epoll_, EPOLL_CTL_ADD, fd, &event) != 0) {
        close(fd);
        return;
    }
    held_.push_back({pid, fd, std::chrono::steady_clock::now()});
    ending_.reset();
}

void GameHold::collect() {
    epoll_event events[8];
    int count = 0;
    const auto now = std::chrono::steady_clock::now();
    while ((count = epoll_wait(epoll_, events, 8, 0)) > 0) {
        for (int i = 0; i < count; ++i) {
            const int fd = events[i].data.fd;
            const auto it = std::find_if(held_.begin(), held_.end(), [&](const Held& held) { return held.fd == fd; });
            if (it != held_.end()) {
                if (now - it->since < starting) ending_ = now + grace;
                held_.erase(it);
            }
            close(fd);  // takes it out of the epoll set too
        }
    }
    if (ending_ && now >= *ending_) ending_.reset();
}

int GameHold::timeout() const {
    if (!ending_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*ending_ - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}
