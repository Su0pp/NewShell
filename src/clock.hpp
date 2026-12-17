#pragma once

#include <chrono>
#include <string>

// Wall clock that wakes the event loop only when the minute changes.
class Clock {
public:
    Clock();
    ~Clock();
    Clock(const Clock&) = delete;
    Clock& operator=(const Clock&) = delete;

    // Becomes readable at each new minute, and when the system time is changed.
    int fd() const { return fd_; }
    // Call when fd() is readable.
    void acknowledge();
    // The current local time in a strftime format, e.g. "%H:%M".
    static std::string format(const char* pattern);
    // Today's date here.
    static std::chrono::year_month_day today();

private:
    void arm();

    int fd_ = -1;
};
