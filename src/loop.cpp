#include "loop.hpp"

void Loop::watch(std::function<Watch()> what, Turn ready) { watches_.push_back({std::move(what), std::move(ready)}); }

void Loop::wait(std::function<int()> wait) { waits_.push_back(std::move(wait)); }

void Loop::runBefore() {
    for (const Turn& turn : before_) turn();
}

bool Loop::sleep(std::span<pollfd> own) {
    fds_.clear();
    for (const Entry& entry : watches_) {
        const Watch watch = entry.what();
        fds_.push_back({watch.fd, watch.events, 0});  // poll() skips a negative descriptor
    }
    fds_.insert(fds_.end(), own.begin(), own.end());
    int timeout = -1;  // without a deadline the process sleeps until something happens
    for (const auto& wait : waits_) timeout = sooner(timeout, wait());
    if (poll(fds_.data(), fds_.size(), timeout) < 0) return false;
    std::copy(fds_.end() - static_cast<std::ptrdiff_t>(own.size()), fds_.end(), own.begin());
    return true;
}

void Loop::runArrived() {
    // By number: what a part does here may make others sign off, but never changes the list.
    for (std::size_t i = 0; i < watches_.size(); ++i)
        if (fds_[i].revents != 0 && watches_[i].ready) watches_[i].ready();
}

void Loop::runAfter() {
    for (const Turn& turn : after_) turn();
}
