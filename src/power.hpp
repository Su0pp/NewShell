#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <string>
#include <vector>

// The machine's battery and its power profile. The battery comes from sysfs, the profile from
// power-profiles-daemon on the system bus (both are optional: a desktop has neither).
// A battery of something connected to the machine: a mouse, a headset, a controller.
struct Peripheral {
    std::string key;   // what identifies it (its address, or its name), to tell the same device apart
    std::string name;
    std::string icon;  // BlueZ-style kind ("input-mouse", "audio-headset", ...), empty if unknown
    int percent = 0;
    bool charging = false;
    bool operator==(const Peripheral&) const = default;
};

struct PowerState {
    bool available = false;  // a battery exists
    int percent = 0;
    enum class Status { Unknown, Discharging, Charging, Full, NotCharging } status = Status::Unknown;
    bool plugged = false;      // mains power is connected
    double watts = 0;          // what the battery gives or takes now
    int minutes = -1;          // to empty or to full; -1 when unknown
    int health = -1;           // full capacity as a percentage of the design capacity
    bool hasProfiles = false;
    std::string profile;       // "power-saver", "balanced" or "performance"
    std::vector<std::string> profiles;  // the ones this machine offers
    std::vector<Peripheral> devices;    // batteries of connected devices (from sysfs; the bar adds Bluetooth ones)
};

class Power {
public:
    Power();
    ~Power();
    Power(const Power&) = delete;
    Power& operator=(const Power&) = delete;

    const PowerState& state() const { return state_; }
    // Milliseconds until it wants to read again.
    int timeout() const;
    // Reads everything again when it is time (or when `force`). True if what is shown changed.
    bool update(bool force = false);
    // Asks power-profiles-daemon for a profile; reads the result at once.
    bool setProfile(const std::string& profile);

private:
    void readProfiles();
    sd_bus* bus() ;

    PowerState state_;
    sd_bus* bus_ = nullptr;
    bool busTried_ = false;
    std::string destination_, path_;  // which of the two interface names answered
    std::chrono::steady_clock::time_point next_{};
    bool first_ = true;
};

// "2 h 5 min", "35 min": for the time left or to full.
std::string durationText(int minutes);
