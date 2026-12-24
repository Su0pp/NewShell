#include "logind.hpp"

#include <fcntl.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <utility>

#include "dbus.hpp"

namespace {

constexpr const char* service = "org.freedesktop.login1";
constexpr const char* managerPath = "/org/freedesktop/login1";
constexpr const char* managerInterface = "org.freedesktop.login1.Manager";
constexpr const char* sessionInterface = "org.freedesktop.login1.Session";

}  // namespace

std::unique_ptr<Logind> Logind::connect() {
    std::unique_ptr<Logind> logind(new Logind());
    try {
        logind->setUp();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "logind unavailable: %s\n", error.what());
        return nullptr;
    }
    return logind;
}

void Logind::setUp() {
    const auto check = [](int result, const char* what) {
        if (result < 0) throw std::runtime_error(std::string(what) + ": " + std::strerror(-result));
    };
    check(sd_bus_open_system(&bus_), "connecting to the system bus");
    // Which session is ours, so that a lock aimed at another one is ignored. Unknown is fine:
    // then every lock request counts.
    sd_bus_message* reply = nullptr;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    if (sd_bus_call_method(bus_, service, managerPath, managerInterface, "GetSessionByPID", &error, &reply,
                           "u", static_cast<std::uint32_t>(getpid())) >= 0) {
        const char* path = nullptr;
        if (sd_bus_message_read(reply, "o", &path) >= 0 && path) session_ = path;
    }
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);

    check(sd_bus_add_match(bus_, &lockSlot_,
                           "type='signal',path_namespace='/org/freedesktop/login1/session',"
                           "interface='org.freedesktop.login1.Session',member='Lock'",
                           onLock, this),
          "subscribing to Lock");
    check(sd_bus_add_match(bus_, &sleepSlot_,
                           "type='signal',path='/org/freedesktop/login1',"
                           "interface='org.freedesktop.login1.Manager',member='PrepareForSleep'",
                           onSleep, this),
          "subscribing to PrepareForSleep");
    // logind says when the list of inhibitors changes.
    sd_bus_add_match(bus_, nullptr,
                     "type='signal',path='/org/freedesktop/login1',"
                     "interface='org.freedesktop.DBus.Properties',member='PropertiesChanged',"
                     "arg0='org.freedesktop.login1.Manager'",
                     onChanged, this);
    askBlocked();
    takeInhibitor();
}

int Logind::onChanged(sd_bus_message*, void* data, sd_bus_error*) {
    static_cast<Logind*>(data)->askBlocked();
    return 0;
}

void Logind::askBlocked() {
    sd_bus_call_method_async(bus_, nullptr, service, managerPath, dbus::properties, "Get", onBlocked, this, "ss",
                             managerInterface, "BlockInhibited");
}

int Logind::onBlocked(sd_bus_message* reply, void* data, sd_bus_error*) {
    if (sd_bus_message_is_method_error(reply, nullptr)) return 0;
    // "sleep:idle:handle-lid-switch"
    const std::string list = ":" + dbus::readVariant(reply).text + ":";
    static_cast<Logind*>(data)->idleBlocked_ = list.find(":idle:") != std::string::npos;
    return 0;
}

void Logind::suspend() {
    if (!bus_) return;
    sd_bus_call_method_async(
        bus_, nullptr, service, managerPath, managerInterface, "Suspend",
        [](sd_bus_message* reply, void*, sd_bus_error*) {
            const sd_bus_error* error = sd_bus_message_get_error(reply);
            if (error) std::fprintf(stderr, "logind would not sleep: %s\n", error->message ? error->message : "no reason given");
            return 0;
        },
        nullptr, "b", 0);
}

Logind::~Logind() {
    releaseInhibitor();
    setAwake(false);
    sd_bus_slot_unref(lockSlot_);
    sd_bus_slot_unref(sleepSlot_);
    sd_bus_flush_close_unref(bus_);
}

int Logind::fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }

short Logind::events() const {
    const int events = bus_ ? sd_bus_get_events(bus_) : 0;
    return static_cast<short>(events);
}

int Logind::timeout() const { return dbus::timeout(bus_); }

bool Logind::process() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            std::fprintf(stderr, "lost the system bus (logind): %s\n", std::strerror(-result));
            lockSlot_ = sd_bus_slot_unref(lockSlot_);
            sleepSlot_ = sd_bus_slot_unref(sleepSlot_);
            bus_ = sd_bus_close_unref(bus_);
        }
    }
    return std::exchange(lockRequested_, false);
}

void Logind::takeInhibitor() {
    if (inhibitor_ >= 0 || !bus_) return;
    sd_bus_message* reply = nullptr;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    if (sd_bus_call_method(bus_, service, managerPath, managerInterface, "Inhibit", &error, &reply, "ssss",
                           "sleep", "NewShell", "Lock the screen before sleeping", "delay") >= 0) {
        int fd = -1;
        if (sd_bus_message_read(reply, "h", &fd) >= 0 && fd >= 0) inhibitor_ = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    }
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
}

bool Logind::setAwake(bool on) {
    if (!on) {
        if (awake_ >= 0) close(awake_);
        awake_ = -1;
        return true;
    }
    if (awake_ >= 0) return true;
    if (!bus_) return false;
    sd_bus_message* reply = nullptr;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    if (sd_bus_call_method(bus_, service, managerPath, managerInterface, "Inhibit", &error, &reply, "ssss",
                           "idle", "NewShell", "Caffeine: keeping the screen awake", "block") >= 0) {
        int fd = -1;
        if (sd_bus_message_read(reply, "h", &fd) >= 0 && fd >= 0) awake_ = fcntl(fd, F_DUPFD_CLOEXEC, 3);
    } else {
        std::fprintf(stderr, "caffeine: logind would not inhibit idle: %s\n",
                     error.message ? error.message : "no reason given");
    }
    sd_bus_message_unref(reply);
    sd_bus_error_free(&error);
    return awake_ >= 0;
}

void Logind::releaseInhibitor() {
    if (inhibitor_ >= 0) close(inhibitor_);
    inhibitor_ = -1;
}

void Logind::setLocked(bool locked) {
    if (!bus_) return;
    if (!session_.empty()) {
        sd_bus_call_method_async(bus_, nullptr, service, session_.c_str(), sessionInterface, "SetLockedHint",
                                 nullptr, nullptr, "b", locked ? 1 : 0);
    }
    // The system may go to sleep now; the lock is in place.
    if (locked) releaseInhibitor();
}

int Logind::onLock(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& logind = *static_cast<Logind*>(data);
    const char* path = sd_bus_message_get_path(signal);
    std::fprintf(stderr, "logind: lock requested (%s)\n", path ? path : "?");
    if (logind.session_.empty() || (path && logind.session_ == path)) logind.lockRequested_ = true;
    return 0;
}

int Logind::onSleep(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& logind = *static_cast<Logind*>(data);
    int going = 0;
    if (sd_bus_message_read(signal, "b", &going) < 0) return 0;
    if (going) {
        logind.lockRequested_ = true;
    } else {
        logind.woke_ = true;
        logind.takeInhibitor();  // woken up: the next sleep waits for the lock again
    }
    return 0;
}
