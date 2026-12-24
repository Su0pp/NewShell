#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Network connections other than Wi-Fi: cables and VPNs.
struct LinksState {
    struct Link {
        std::string id;     // what toggle() takes
        std::string name;   // "enp3s0", "Work"
        bool vpn = false;
        bool active = false, busy = false;
        bool cable = true;  // wired: something is plugged in
        std::string detail;  // "1 Gb/s", "WireGuard"
        std::string error;   // what went wrong the last time
    };
    std::vector<Link> links;  // cables first, then VPNs by name

    const Link* wired() const;  // the first cable in use
    const Link* vpn() const;    // the first VPN in use
};

// Follows NetworkManager on the system bus, beside Wifi, without blocking. Changes are rare here, so
// everything is read again when something moves instead of being tracked piece by piece.
class Links {
public:
    static std::unique_ptr<Links> connect();  // nullptr without a system bus
    ~Links();
    Links(const Links&) = delete;
    Links& operator=(const Links&) = delete;

    int fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }
    short events() const { return static_cast<short>(bus_ ? sd_bus_get_events(bus_) : 0); }
    int timeout() const;
    bool process();  // true when what is shown changed

    const LinksState& state() const { return state_; }
    void toggle(const std::string& id);

private:
    struct Device {
        std::string path, interface;
        unsigned type = 0, state = 0, speed = 0;
        bool carrier = false, managed = true;
    };
    struct Active {
        std::string path, profile;
        unsigned state = 0;
    };
    struct Profile {
        std::string path, name, type, service;
    };
    struct Pending {
        Links* owner;
        std::string path;
    };

    Links() = default;
    void soon();
    void fetch();
    void build();
    void fail(const std::string& id, const std::string& why);
    void call(sd_bus_message* message, const std::string& id);

    static int onSignal(sd_bus_message* signal, void* data, sd_bus_error*);
    static int onState(sd_bus_message* signal, void* data, sd_bus_error*);
    static int onObjects(sd_bus_message* reply, void* data, sd_bus_error*);
    static int onList(sd_bus_message* reply, void* data, sd_bus_error*);
    static int onProfile(sd_bus_message* reply, void* data, sd_bus_error*);
    static int onDone(sd_bus_message* reply, void* data, sd_bus_error*);

    sd_bus* bus_ = nullptr;
    std::vector<Device> devices_;
    std::vector<Active> actives_;
    std::vector<Profile> profiles_;
    std::map<std::string, std::string> errors_;
    LinksState state_;
    bool wanted_ = false, changed_ = false;
    std::chrono::steady_clock::time_point fetchAt_{};
};
