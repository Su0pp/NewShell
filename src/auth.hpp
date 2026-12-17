#pragma once

#include <condition_variable>
#include <mutex>
#include <optional>
#include <string>
#include <thread>

// Checks the user's password with PAM on a worker thread, because PAM may take seconds (it
// waits on purpose after a wrong password).
class Authenticator {
public:
    Authenticator();
    ~Authenticator();
    Authenticator(const Authenticator&) = delete;
    Authenticator& operator=(const Authenticator&) = delete;

    // Becomes readable when an answer is ready.
    int fd() const { return event_; }
    // Starts checking; the password is wiped from the argument. False while one is running.
    bool submit(std::string& password);
    bool busy() const { return busy_; }
    // Call when fd() is readable: true for a right password, false for a wrong one, nothing
    // when no answer was waiting.
    std::optional<bool> collect();
    // The PAM service that will be asked, for the log.
    const std::string& service() const { return service_; }

private:
    void work();

    int event_ = -1;
    std::string user_;
    std::string service_;
    bool busy_ = false;  // main thread only

    std::mutex mutex_;
    std::condition_variable wake_;
    std::string pending_;
    bool havePending_ = false;
    bool stopping_ = false;
    std::optional<bool> answer_;
    std::thread thread_;
};
