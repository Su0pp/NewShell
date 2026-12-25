#pragma once

#include <sys/types.h>

#include <string>
#include <vector>

// Small things about the machine the control centre shows or changes.
namespace sys {

// Who is logged in.
std::string userName();
// "up 8 hours, 29 minutes", or empty if it cannot be read.
std::string uptimeText();

// Runs a program and forgets about it. Nothing is waited for, and nothing is
// left behind as a zombie.
void spawn(const std::vector<std::string>& command);

// The screen's backlight, when the machine has one (a laptop panel).
struct Backlight {
    bool available = false;
    float value = 0;  // 0 to 1
};
Backlight readBacklight();
// Asks brightnessctl to set it; 0.01 is the least, so the screen never goes black.
void setBacklight(float value);

// The laptop battery, when there is one.
struct Battery {
    bool available = false;
    int percent = 0;
    bool charging = false;
};
Battery readBattery();

// The pid of a hyprsunset that is running (not one this shell started and still holds), or -1.
pid_t runningHyprsunset();

// A warm screen tint. It lasts as long as its program runs, so switching it
// off ends that program.
class NightMode {
public:
    ~NightMode();

    // On when this shell's own hyprsunset runs, or when it has told one that was running already
    // (only one can hold the screen) to take the tint.
    bool on() const { return pid_ > 0 || external_; }
    // The colour temperature it runs at, while it runs.
    int kelvin() const { return kelvin_; }
    // False if it could not be started.
    bool set(bool on, int kelvin = 4000);
    // Another temperature while it is on.
    void retune(int kelvin);
    // For the event loop: becomes readable when the program has ended.
    int fd() const { return pidfd_; }
    // True if it ended by itself, so the tile has to show off.
    bool collect();

private:
    void stop();
    // Where what hyprsunset says is kept (it truncates it each time it starts).
    static std::string logPath();
    std::string lastWords() const;

    pid_t pid_ = -1;
    int pidfd_ = -1;
    int kelvin_ = 0;
    bool external_ = false;
};

// Log out, restart or power off.
void logout();
void reboot();
void powerOff();
void suspend();
void lock();

}  // namespace sys
