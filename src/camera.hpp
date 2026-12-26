#pragma once

#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// Who has a camera open. The kernel says when a camera's device file is opened or closed, so nothing is asked
// while nobody does; then the processes that hold it are looked up, on a thread of its own.
class Cameras {
public:
    struct User {
        int pid = 0;
        std::string program;  // the name of its executable
        bool operator==(const User&) const = default;
    };

    Cameras();
    ~Cameras();
    Cameras(const Cameras&) = delete;
    Cameras& operator=(const Cameras&) = delete;

    int fd() const { return event_; }
    // Call when fd() is readable. True when the users changed.
    bool collect();
    const std::vector<User>& users() const { return users_; }

private:
    void work();

    int event_ = -1, stop_ = -1;
    std::vector<User> users_;  // main thread only
    std::mutex mutex_;
    std::vector<User> latest_;
    std::thread thread_;
};
