#include "clock.hpp"

#include <sys/timerfd.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <ctime>
#include <system_error>

namespace {

[[noreturn]] void fail(const char* what) {
    throw std::system_error(errno, std::generic_category(), what);
}

}  // namespace

Clock::Clock() {
    fd_ = timerfd_create(CLOCK_REALTIME, TFD_CLOEXEC | TFD_NONBLOCK);
    if (fd_ < 0) fail("timerfd_create");
    try {
        arm();
    } catch (...) {
        close(fd_);
        throw;
    }
}

Clock::~Clock() { close(fd_); }

void Clock::arm() {
    timespec now{};
    if (clock_gettime(CLOCK_REALTIME, &now) != 0) fail("clock_gettime");

    // First expiry exactly on the next minute, then every 60 seconds. Absolute
    // time means it also fires right after resuming from suspend, and
    // CANCEL_ON_SET reports manual or NTP time jumps.
    itimerspec timer{};
    timer.it_value.tv_sec = (now.tv_sec / 60 + 1) * 60;
    timer.it_interval.tv_sec = 60;
    if (timerfd_settime(fd_, TFD_TIMER_ABSTIME | TFD_TIMER_CANCEL_ON_SET, &timer, nullptr) != 0)
        fail("timerfd_settime");
}

void Clock::acknowledge() {
    std::uint64_t expirations = 0;
    if (read(fd_, &expirations, sizeof expirations) < 0) {
        if (errno == ECANCELED) {
            arm();  // the system time jumped: line up with the new minutes
        } else if (errno != EAGAIN && errno != EINTR) {
            fail("reading the clock timer");
        }
    }
}

namespace {

std::tm localNow() {
    tzset();  // picks up a time zone change without a restart
    // Not std::time(): it reads a coarser clock that can still show the old
    // second when the timer fires exactly on the new minute.
    timespec now{};
    clock_gettime(CLOCK_REALTIME, &now);
    std::tm local{};
    localtime_r(&now.tv_sec, &local);
    return local;
}

}  // namespace

std::chrono::year_month_day Clock::today() {
    const std::tm local = localNow();
    return std::chrono::year{local.tm_year + 1900} /
           std::chrono::month{static_cast<unsigned>(local.tm_mon + 1)} /
           std::chrono::day{static_cast<unsigned>(local.tm_mday)};
}

std::string Clock::format(const char* pattern) {
    const std::tm local = localNow();
    char buffer[128] = {};
    std::strftime(buffer, sizeof buffer, pattern, &local);
    return buffer;
}
