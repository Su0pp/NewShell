#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <deque>
#include <map>
#include <memory>
#include <string>
#include <vector>

// What the control centre shows about Wi-Fi at one moment.
struct WifiState {
    enum class Security { Open, Password, Enterprise };

    struct Network {
        std::string ssid;
        int strength = 0;  // percent
        Security security = Security::Open;
        bool saved = false;   // NetworkManager has a profile for it
        bool active = false;  // connected
        bool busy = false;    // connecting
    };

    bool available = false;  // NetworkManager is running and there is a Wi-Fi device
    bool enabled = false;    // the radio is on
    bool scanning = false;
    // What went wrong with the last attempt, and with which network. Cleared by
    // the next attempt or by clearError().
    std::string error;
    std::string errorSsid;
    // Connected first, then saved ones, then the rest by signal strength.
    std::vector<Network> networks;

    const Network* active() const;
    const Network* connecting() const;
};

// Follows NetworkManager on the system bus. Everything is asynchronous, so a
// network that takes its time cannot freeze the bar.
class Wifi {
public:
    // nullptr when there is no system bus.
    static std::unique_ptr<Wifi> connect();
    ~Wifi();
    Wifi(const Wifi&) = delete;
    Wifi& operator=(const Wifi&) = delete;

    // For the event loop, as in Bluetooth.
    int fd() const;
    short events() const;
    int timeout() const;  // also wakes up for the next scan and for a stalled attempt
    // Handles whatever has arrived. True if what is shown may have changed.
    bool process();

    WifiState state() const;
    void setEnabled(bool enabled);
    // While the Wi-Fi page is in view the list is kept fresh: a scan now and
    // then every few seconds. Otherwise nothing is scanned.
    void setWatching(bool watching);
    // Connects to a network; the password is for a network NetworkManager has
    // no profile for yet, and ignored otherwise.
    void connectTo(const std::string& ssid, const std::string& password);
    void disconnect();
    // Deletes the saved profiles for a network.
    void forget(const std::string& ssid);
    void clearError();
    // Looks for networks now.
    void rescan() { scan(); }

private:
    struct AccessPoint {
        std::string ssid;
        std::string raw;  // the SSID as the bytes it is
        int strength = 0;
        unsigned flags = 0, wpa = 0, rsn = 0;
    };
    struct Attempt {
        bool active = false;
        std::string ssid;
        std::string created;  // the profile made for it, to delete if it fails
        bool sawProgress = false;
        std::chrono::steady_clock::time_point started;
    };

    Wifi() = default;

    void setUp();
    void fetchAll();
    void fetchSettings();
    void reset();
    void apply(const std::string& path, const std::string& interface, sd_bus_message* message);
    void remove(const std::string& path, const std::string& interface);
    void deviceState(unsigned state);
    void finish(bool success, const std::string& why);
    void scan();
    void callAsync(sd_bus_message* call, sd_bus_message_handler_t handler);

    static int onObjects(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onChanged(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onAdded(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onRemoved(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onOwner(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onSettingsChanged(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onList(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onProfile(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onActivated(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onAddedActive(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onIgnored(sd_bus_message* reply, void* data, sd_bus_error* error);

    sd_bus* bus_ = nullptr;
    std::vector<sd_bus_slot*> matches_;
    std::vector<sd_bus_slot*> calls_;  // calls under way, so they can be dropped
    sd_bus_slot* objectsCall_ = nullptr;
    sd_bus_slot* listCall_ = nullptr;
    bool listAgain_ = false;
    int profilesPending_ = 0;

    bool present_ = false;  // NetworkManager is on the bus
    bool enabled_ = false;
    std::string device_;      // the Wi-Fi device's object path
    unsigned deviceState_ = 0;
    std::string activeAp_;    // object path of the access point in use
    std::map<std::string, AccessPoint> aps_;           // by object path
    std::map<std::string, std::string> profiles_;      // saved profile path -> SSID bytes
    std::map<std::string, std::string> newProfiles_;   // being read
    struct Read {
        Wifi* owner;
        std::string path;
    };
    std::deque<Read> profilePaths_;                    // the reads under way
    std::map<std::string, unsigned> states_;           // every device's state, by path
    Attempt attempt_;
    std::string error_, errorSsid_;
    bool watching_ = false;
    std::chrono::steady_clock::time_point nextScan_{};
    std::chrono::steady_clock::time_point scanEnds_{};
    bool scanning_ = false;
    bool changed_ = false;
    int lastBucket_ = -1;  // the connected network's signal, as the tile shows it
};
