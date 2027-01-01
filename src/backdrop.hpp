#pragma once

#include <condition_variable>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include "image.hpp"

// Blurred, darkened versions of the wallpaper for the lock screen, made on a worker thread:
// a big picture takes a moment to decode and the lock must not wait for it.
class Backdrops {
public:
    Backdrops();
    ~Backdrops();
    Backdrops(const Backdrops&) = delete;
    Backdrops& operator=(const Backdrops&) = delete;

    // Becomes readable when one is ready.
    int fd() const { return event_; }
    // Call when fd() is readable. True if a new one is available.
    bool collect();

    // The picture cut to a monitor's shape, or nullptr while it is made (the first call
    // starts it) or when it cannot be.
    std::shared_ptr<const Image> get(const std::string& path, int width, int height);

private:
    struct Job {
        std::string key, path;
        int width = 0, height = 0;  // the shape, as a ratio
        int screenWidth = 0;
    };
    void work();

    int event_ = -1;
    std::map<std::string, std::shared_ptr<const Image>> done_;  // main thread only; null = failed
    std::map<std::string, bool> asked_;                         // main thread only

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<std::pair<std::string, std::shared_ptr<const Image>>> finished_;
    bool stopping_ = false;
    std::thread thread_;
};
