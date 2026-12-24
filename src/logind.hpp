#pragma once

#include <systemd/sd-bus.h>

#include <memory>
#include <string>
#include <utility>

// Listens to systemd-logind: "lock the session" (from loginctl, an idle daemon or a lid
// switch), and going to sleep, which the shell must lock before. Also tells logind when the
// screen is locked.
class Logind {
public:
    // nullptr when there is no system bus.
    static std::unique_ptr<Logind> connect();
    ~Logind();
    Logind(const Logind&) = delete;
    Logind& operator=(const Logind&) = delete;

    int fd() const;
    short events() const;
    int timeout() const;
    // Handles what arrived. True if the screen should be locked now.
    bool process();

    // The screen is locked or not: tells logind, and lets a sleep that waited for the lock go
    // ahead.
    void setLocked(bool locked);

    // Caffeine: holds an "idle" block inhibitor, which idle daemons such as hypridle respect, so the
    // screen does not dim, lock or sleep on its own. False if logind said no.
    bool setAwake(bool on);
    // Some program holds an "idle" block inhibitor (caffeine's own counts too).
    bool idleBlocked() const { return idleBlocked_; }
    // Puts the computer to sleep. The lock comes up first (see process()).
    void suspend();
    // True once after waking up.
    bool takeWoke() { return std::exchange(woke_, false); }
    bool awake() const { return awake_ >= 0; }

private:
    Logind() = default;
    void setUp();
    void takeInhibitor();
    void releaseInhibitor();

    static int onLock(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onChanged(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onBlocked(sd_bus_message* reply, void* data, sd_bus_error* error);
    void askBlocked();
    static int onSleep(sd_bus_message* signal, void* data, sd_bus_error* error);

    sd_bus* bus_ = nullptr;
    sd_bus_slot* lockSlot_ = nullptr;
    sd_bus_slot* sleepSlot_ = nullptr;
    std::string session_;  // the session's object path, if it is known
    int inhibitor_ = -1;   // delays sleep until the lock is up
    int awake_ = -1;       // caffeine's idle inhibitor
    bool lockRequested_ = false;
    bool idleBlocked_ = false;
    bool woke_ = false;
};
