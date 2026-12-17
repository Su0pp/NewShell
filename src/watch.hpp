#pragma once

#include <chrono>
#include <map>
#include <string>
#include <utility>
#include <vector>

// The keyboard's lock lights, polled: nothing tells a program that Caps Lock was pressed while
// another window has the focus, but the kernel keeps each light's state in /sys/class/leds.
class LockLeds {
public:
    LockLeds();
    ~LockLeds();
    LockLeds(const LockLeds&) = delete;
    LockLeds& operator=(const LockLeds&) = delete;

    // Milliseconds until poll() has something to do.
    int timeout() const;
    // Reads the lights if it is time to. The keys that changed since the last read, as
    // ("caps" | "num" | "scroll", on). The first read only learns the state.
    std::vector<std::pair<std::string, bool>> poll();

private:
    using Clock = std::chrono::steady_clock;

    void scan();
    void closeAll();
    bool lit(const std::string& key);

    std::string directory_;
    std::map<std::string, std::vector<int>> files_;  // key -> brightness files, kept open (one read each time)
    std::map<std::string, bool> state_;
    bool learned_ = false;
    Clock::time_point next_{};
    Clock::time_point scanned_{};
};

// USB devices coming and going, from the kernel's own events (no udev needed).
class UsbWatch {
public:
    struct Event {
        bool added = false;
        std::string name;
    };

    UsbWatch();
    ~UsbWatch();
    UsbWatch(const UsbWatch&) = delete;
    UsbWatch& operator=(const UsbWatch&) = delete;

    // For the event loop: -1 when nothing can be watched.
    int fd() const { return fd_; }
    // Reads what has arrived.
    std::vector<Event> read();

private:
    void scan();
    void handle(const std::string& message, std::vector<Event>& out);
    void note(Event event, std::vector<Event>& out);

    int fd_ = -1;
    bool fifo_ = false;  // NEWSHELL_USB_FIFO: lines "add NAME" / "remove NAME", for testing
    std::string pending_;
    std::map<std::string, std::string> names_;  // device path -> product name
    std::string lastName_;
    bool lastAdded_ = false;
    std::chrono::steady_clock::time_point lastAt_{};
};
