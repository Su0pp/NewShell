#pragma once

#include <systemd/sd-bus.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

// What the bar shows about Bluetooth at one moment.
struct BluetoothState {
    struct Device {
        std::string path;  // identifies it
        std::string name;
        std::string icon;  // BlueZ's guess at the kind: "audio-headset", "input-mouse", ...
        bool paired = false;
        bool connected = false;
        bool busy = false;  // connecting or disconnecting
        int battery = -1;   // percent, -1 if unknown
    };

    // A device being paired that wants something from the person: to see that a code matches, to
    // type a code shown here on the device, or to type in the device's code.
    struct Prompt {
        enum class Kind { None, Confirm, Authorize, Show, Enter };
        Kind kind = Kind::None;
        std::string path, name;
        std::string code;      // the code to compare or type ("123456"), empty for Enter and Authorize
        bool digits = false;   // Enter: a six-digit passkey (true) or a PIN of up to 16 characters
        int entered = -1;      // Show: how many digits have been typed on the device, when it says
    };

    bool available = false;  // BlueZ is running and there is an adapter
    bool powered = false;
    bool discovering = false;  // scanning for new devices
    // Paired devices, connected first, then (while scanning) the ones found.
    std::vector<Device> devices;
    Prompt prompt;
    std::string failed;  // the device whose pairing failed last, until it is tried again
};

// Follows BlueZ on the system bus. Everything is asynchronous, so a device that
// takes its time to connect cannot freeze the bar.
class Bluetooth {
public:
    // nullptr when there is no system bus.
    static std::unique_ptr<Bluetooth> connect();
    ~Bluetooth();
    Bluetooth(const Bluetooth&) = delete;
    Bluetooth& operator=(const Bluetooth&) = delete;

    // For the event loop, as in Media.
    int fd() const;
    short events() const;
    int timeout() const;
    // Handles whatever has arrived. True if the state changed.
    bool process();

    BluetoothState state() const;
    void setPowered(bool powered);
    void setScanning(bool scanning);
    // Pairs with a device that is not paired yet, then connects it.
    void pair(const std::string& path);
    // Connects a device that is not connected, or disconnects one that is.
    void toggle(const std::string& path);
    // The answer to the prompt: yes (with what was typed, for Enter) or no. No also stops a pairing
    // that only shows a code.
    void answer(bool accept, const std::string& typed = {});

private:
    struct Device;

    Bluetooth() = default;

    void setUp();
    void fetchAll();
    void reset();
    void apply(const std::string& path, const std::string& interface, sd_bus_message* message);

    static int onObjects(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onChanged(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onAdded(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onRemoved(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onOwner(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onConnectDone(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onPowerDone(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onScanDone(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onPairDone(sd_bus_message* reply, void* data, sd_bus_error* error);
    // org.bluez.Agent1: BlueZ asks these while a pairing started here is under way.
    static int onAgent(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onAgentCancel(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onAgentQuiet(sd_bus_message* call, void* data, sd_bus_error* error);
    static const sd_bus_vtable agentVtable_[];
    void registerAgent();
    void dropPrompt();
    std::string nameOf(const std::string& path) const;

    sd_bus* bus_ = nullptr;
    std::vector<sd_bus_slot*> matches_;
    sd_bus_slot* objectsCall_ = nullptr;
    sd_bus_slot* powerCall_ = nullptr;
    std::string adapter_;  // object path; empty without one
    bool powered_ = false;
    bool discovering_ = false;
    sd_bus_slot* scanCall_ = nullptr;
    std::map<std::string, std::unique_ptr<Device>> devices_;  // by object path
    sd_bus_slot* agent_ = nullptr;
    BluetoothState::Prompt prompt_;
    sd_bus_message* asking_ = nullptr;  // the call waiting for the person's answer
    std::string failed_;
    bool changed_ = false;
};
