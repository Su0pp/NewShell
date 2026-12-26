#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

// A phone, tablet or another computer that KDE Connect knows.
struct PhoneDevice {
    enum class Pairing { None, Asked, Asks, Paired };  // Asked: from here. Asks: it wants to pair with us.

    std::string id, name;
    std::string kind;  // "smartphone", "tablet", "desktop", "laptop", "tv"
    Pairing pairing = Pairing::None;
    std::string key;   // to compare with what the other shows while pairing
    bool reachable = false;
    int battery = -1;  // percent, -1 if unknown
    bool charging = false;
    std::string network;  // "5G", empty if unknown
    // What it lets this computer do.
    bool rings = false, takesFiles = false, takesClipboard = false, browses = false;

    bool connected() const { return pairing == Pairing::Paired && reachable; }
    bool operator==(const PhoneDevice&) const = default;
};

struct PhoneState {
    bool installed = false;  // KDE Connect is
    bool running = false;
    // Connected ones first, then paired ones out of reach, then others nearby.
    std::vector<PhoneDevice> devices;

    // The one the control centre's card is about: a phone rather than a computer. nullptr when none is paired.
    const PhoneDevice* main() const;
    const PhoneDevice* find(const std::string& id) const;
};

// Follows KDE Connect on the session bus. Its own service does the work, and shows the phone's notifications;
// this tells what there is, and asks for things to be done.
class Phone {
public:
    struct Event {
        std::string title, detail;
        std::string folder;  // to open, when the phone's files are ready
        bool bad = false;
    };

    static std::unique_ptr<Phone> connect();  // nullptr without a session bus
    ~Phone();
    Phone(const Phone&) = delete;
    Phone& operator=(const Phone&) = delete;

    int fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }
    short events() const { return static_cast<short>(bus_ ? sd_bus_get_events(bus_) : 0); }
    int timeout() const;
    // Handles whatever has arrived. True if the state changed.
    bool process();
    std::vector<Event> take() { return std::exchange(happened_, {}); }
    const PhoneState& state() const { return state_; }

    // Starts KDE Connect if it is not running. Without this it is only started when something is paired.
    void start();
    // Looks for devices on the network again.
    void refresh();
    void pair(const std::string& id);
    void accept(const std::string& id);
    void cancel(const std::string& id);  // or refuse
    void unpair(const std::string& id);
    void ring(const std::string& id);
    void sendClipboard(const std::string& id);
    void send(const std::string& id, const std::vector<std::string>& uris);
    void sendPaths(const std::string& id, const std::vector<std::string>& paths);
    // Asks for files with the system's own dialog, then sends them.
    void chooseFiles(const std::string& id);
    void browse(const std::string& id);

private:
    using Reply = std::function<void(sd_bus_message* reply, const char* error)>;

    Phone() = default;
    sd_bus_message* message(const std::string& path, const char* interface, const char* member);
    void call(sd_bus_message* message, Reply reply = {}, std::uint64_t patience = 0);
    void device(const std::string& id, const char* plugin, const char* member, Reply reply = {});
    void soon(std::chrono::milliseconds wait);
    void fetch();
    void fetchDevice(const std::string& id, unsigned round);
    void answered(unsigned round);
    std::string nameOf(const std::string& id) const;
    void failed(const std::string& title, const char* error);

    static int onReply(sd_bus_message* reply, void* data, sd_bus_error*);
    static int onSignal(sd_bus_message* signal, void* data, sd_bus_error*);
    static int onOwner(sd_bus_message* signal, void* data, sd_bus_error*);
    static int onChosen(sd_bus_message* signal, void* data, sd_bus_error*);

    sd_bus* bus_ = nullptr;
    PhoneState state_;
    std::map<std::string, PhoneDevice> next_;  // being asked for
    unsigned round_ = 0;
    int waiting_ = 0;
    sd_bus_slot* dialog_ = nullptr;  // the file dialog's answer
    std::string dialogFor_;
    std::vector<Event> happened_;
    bool changed_ = false, wanted_ = false, starting_ = false;
    std::chrono::steady_clock::time_point fetchAt_{};
};
