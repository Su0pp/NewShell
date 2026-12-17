#include "bluetooth.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "dbus.hpp"

namespace {

using dbus::clipped;
using dbus::readDictionary;
using dbus::readVariant;

constexpr const char* service = "org.bluez";
constexpr const char* adapterInterface = "org.bluez.Adapter1";
constexpr const char* deviceInterface = "org.bluez.Device1";
constexpr const char* batteryInterface = "org.bluez.Battery1";
constexpr const char* agentPath = "/org/shellnew/bluetooth/agent";

}  // namespace

struct Bluetooth::Device {
    Bluetooth* owner = nullptr;
    std::string path;
    std::string name;
    std::string alias;
    std::string icon;
    bool paired = false;
    bool connected = false;
    int battery = -1;
    bool pairing = false;         // Pair is under way, and Connect follows
    sd_bus_slot* call = nullptr;  // a Connect, Disconnect or Pair under way

    ~Device() { sd_bus_slot_unref(call); }
};

std::unique_ptr<Bluetooth> Bluetooth::connect() {
    std::unique_ptr<Bluetooth> bluetooth(new Bluetooth());
    try {
        bluetooth->setUp();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "bluetooth unavailable: %s\n", error.what());
        return nullptr;
    }
    return bluetooth;
}

void Bluetooth::setUp() {
    const auto check = [](int result, const char* what) {
        if (result < 0)
            throw std::runtime_error(std::string(what) + ": " + std::strerror(-result));
    };
    check(sd_bus_open_system(&bus_), "connecting to the system bus");

    // Subscribe before listing, so nothing is missed in between.
    const auto match = [&](const char* rule, sd_bus_message_handler_t handler) {
        sd_bus_slot* slot = nullptr;
        check(sd_bus_add_match(bus_, &slot, rule, handler, this), "subscribing to signals");
        matches_.push_back(slot);
    };
    match("type='signal',sender='org.bluez',path_namespace='/org/bluez',"
          "interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'",
          onChanged);
    match("type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',"
          "member='InterfacesAdded'",
          onAdded);
    match("type='signal',sender='org.bluez',interface='org.freedesktop.DBus.ObjectManager',"
          "member='InterfacesRemoved'",
          onRemoved);
    match("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
          "member='NameOwnerChanged',arg0='org.bluez'",
          onOwner);
    check(sd_bus_add_object_vtable(bus_, &agent_, agentPath, "org.bluez.Agent1", agentVtable_, this),
          "offering a pairing agent");
    fetchAll();
}

Bluetooth::~Bluetooth() {
    dropPrompt();
    sd_bus_slot_unref(agent_);
    devices_.clear();
    sd_bus_slot_unref(objectsCall_);
    sd_bus_slot_unref(powerCall_);
    sd_bus_slot_unref(scanCall_);
    for (sd_bus_slot* slot : matches_) sd_bus_slot_unref(slot);
    sd_bus_flush_close_unref(bus_);
}

int Bluetooth::fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }

short Bluetooth::events() const {
    const int events = bus_ ? sd_bus_get_events(bus_) : 0;
    return events > 0 ? static_cast<short>(events) : 0;
}

int Bluetooth::timeout() const { return dbus::timeout(bus_); }

bool Bluetooth::process() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            std::fprintf(stderr, "lost the system bus: %s\n", std::strerror(-result));
            reset();
            for (sd_bus_slot* slot : matches_) sd_bus_slot_unref(slot);
            matches_.clear();
            objectsCall_ = sd_bus_slot_unref(objectsCall_);
            powerCall_ = sd_bus_slot_unref(powerCall_);
            scanCall_ = sd_bus_slot_unref(scanCall_);
            dropPrompt();
            agent_ = sd_bus_slot_unref(agent_);
            bus_ = sd_bus_close_unref(bus_);
        }
    }
    return std::exchange(changed_, false);
}

// Asks for every object BlueZ has. Without auto-start, so that a bar on a
// machine without Bluetooth does not wake the daemon.
void Bluetooth::fetchAll() {
    sd_bus_slot_unref(std::exchange(objectsCall_, nullptr));
    sd_bus_message* call = nullptr;
    if (sd_bus_message_new_method_call(bus_, &call, service, "/",
                                       "org.freedesktop.DBus.ObjectManager",
                                       "GetManagedObjects") < 0)
        return;
    sd_bus_message_set_auto_start(call, 0);
    sd_bus_call_async(bus_, &objectsCall_, call, onObjects, this, 0);
    sd_bus_message_unref(call);
}

// Forgets everything, as when the daemon goes away.
void Bluetooth::reset() {
    if (adapter_.empty() && devices_.empty() && !powered_) return;
    adapter_.clear();
    powered_ = false;
    discovering_ = false;
    devices_.clear();
    changed_ = true;
}

BluetoothState Bluetooth::state() const {
    BluetoothState state;
    state.available = !adapter_.empty();
    state.powered = powered_;
    state.discovering = discovering_;
    if (!state.available) return state;
    // A device found while scanning often has only its address for a name; such
    // ones are not worth listing.
    const auto isAddress = [](const std::string& name) {
        return name.size() == 17 && name[2] == '-' && name[5] == '-';
    };
    for (const auto& [path, device] : devices_) {
        const std::string name = device->alias.empty() ? device->name : device->alias;
        if (!device->paired && (!discovering_ || name.empty() || isAddress(name))) continue;
        state.devices.push_back({path, name, device->icon, device->paired, device->connected,
                                 device->call != nullptr, device->battery});
    }
    state.prompt = prompt_;
    state.failed = failed_;
    std::ranges::stable_sort(state.devices, [](const auto& a, const auto& b) {
        if (a.connected != b.connected) return a.connected;
        if (a.paired != b.paired) return a.paired;
        return a.name < b.name;
    });
    return state;
}

void Bluetooth::setPowered(bool powered) {
    if (!bus_ || adapter_.empty() || powerCall_) return;
    sd_bus_call_method_async(bus_, &powerCall_, service, adapter_.c_str(), dbus::properties,
                             "Set", onPowerDone, this, "ssv", adapterInterface, "Powered", "b",
                             powered ? 1 : 0);
}

void Bluetooth::setScanning(bool scanning) {
    if (!bus_ || adapter_.empty() || scanCall_ || scanning == discovering_) return;
    sd_bus_call_method_async(bus_, &scanCall_, service, adapter_.c_str(), adapterInterface,
                             scanning ? "StartDiscovery" : "StopDiscovery", onScanDone, this, "");
}

void Bluetooth::pair(const std::string& path) {
    const auto found = devices_.find(path);
    if (!bus_ || found == devices_.end() || found->second->call) return;
    Device& device = *found->second;
    device.pairing = true;
    if (failed_ == path) failed_.clear();
    sd_bus_call_method_async(bus_, &device.call, service, path.c_str(), deviceInterface, "Pair",
                             onPairDone, &device, "");
    changed_ = true;
}

void Bluetooth::toggle(const std::string& path) {
    const auto found = devices_.find(path);
    if (!bus_ || found == devices_.end() || found->second->call) return;
    Device& device = *found->second;
    sd_bus_call_method_async(bus_, &device.call, service, path.c_str(), deviceInterface,
                             device.connected ? "Disconnect" : "Connect", onConnectDone,
                             &device, "");
    changed_ = true;  // it is busy now
}

// Reads one interface's a{sv} of properties.
void Bluetooth::apply(const std::string& path, const std::string& interface,
                      sd_bus_message* message) {
    const bool isAdapter = interface == adapterInterface;
    const bool isDevice = interface == deviceInterface;
    const bool isBattery = interface == batteryInterface;
    if (!isAdapter && !isDevice && !isBattery) {
        sd_bus_message_skip(message, "a{sv}");
        return;
    }

    Device* device = nullptr;
    if (isDevice || isBattery) {
        auto& slot = devices_[path];
        if (!slot) {
            slot = std::make_unique<Device>();
            slot->owner = this;
            slot->path = path;
        }
        device = slot.get();
    }

    readDictionary(message, [&](std::string_view key) {
        const dbus::Value value = readVariant(message);
        if (isAdapter) {
            // The first adapter is the one that is used.
            if (adapter_.empty()) adapter_ = path;
            if (adapter_ != path) return;
            if (key == "Powered") powered_ = value.number != 0;
            if (key == "Discovering") discovering_ = value.number != 0;
        } else if (isBattery) {
            if (key == "Percentage") device->battery = static_cast<int>(value.number);
        } else if (key == "Name") {
            device->name = clipped(value.text, 80);
        } else if (key == "Alias") {
            device->alias = clipped(value.text, 80);
        } else if (key == "Icon") {
            device->icon = clipped(value.text, 40);
        } else if (key == "Paired") {
            device->paired = value.number != 0;
        } else if (key == "Connected") {
            device->connected = value.number != 0;
        }
    });
    if (isAdapter && adapter_.empty()) adapter_ = path;
    changed_ = true;
}

int Bluetooth::onObjects(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    bluetooth.objectsCall_ = sd_bus_slot_unref(bluetooth.objectsCall_);
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        bluetooth.reset();  // no BlueZ (yet); NameOwnerChanged will tell
        return 0;
    }
    // BlueZ is there: our agent answers for the pairings started here.
    bluetooth.registerAgent();
    if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") < 0) return 0;
    while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
        const char* path = nullptr;
        if (sd_bus_message_read_basic(reply, 'o', &path) <= 0) break;
        const std::string object = path;
        if (sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") >= 0) {
            while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
                const char* interface = nullptr;
                if (sd_bus_message_read_basic(reply, 's', &interface) <= 0) break;
                bluetooth.apply(object, interface, reply);
                sd_bus_message_exit_container(reply);
            }
            sd_bus_message_exit_container(reply);
        }
        sd_bus_message_exit_container(reply);
    }
    bluetooth.changed_ = true;
    return 0;
}

int Bluetooth::onChanged(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    const char* path = sd_bus_message_get_path(signal);
    const char* interface = nullptr;
    if (!path || sd_bus_message_read_basic(signal, 's', &interface) < 0) return 0;
    // A property of something unknown cannot be a device we list: apply() makes
    // an entry, which stays unpaired and hidden until its paired flag is seen.
    bluetooth.apply(path, interface, signal);
    return 0;
}

int Bluetooth::onAdded(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    const char* path = nullptr;
    if (sd_bus_message_read_basic(signal, 'o', &path) < 0) return 0;
    const std::string object = path;
    if (sd_bus_message_enter_container(signal, 'a', "{sa{sv}}") < 0) return 0;
    while (sd_bus_message_enter_container(signal, 'e', "sa{sv}") > 0) {
        const char* interface = nullptr;
        if (sd_bus_message_read_basic(signal, 's', &interface) <= 0) break;
        bluetooth.apply(object, interface, signal);
        sd_bus_message_exit_container(signal);
    }
    sd_bus_message_exit_container(signal);
    return 0;
}

int Bluetooth::onRemoved(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    const char* path = nullptr;
    if (sd_bus_message_read_basic(signal, 'o', &path) < 0) return 0;
    const std::string object = path;
    if (sd_bus_message_enter_container(signal, 'a', "s") < 0) return 0;
    const char* interface = nullptr;
    while (sd_bus_message_read_basic(signal, 's', &interface) > 0) {
        if (object == bluetooth.adapter_ && std::strcmp(interface, adapterInterface) == 0) {
            bluetooth.adapter_.clear();
            bluetooth.powered_ = false;
            bluetooth.changed_ = true;
        } else if (std::strcmp(interface, deviceInterface) == 0) {
            bluetooth.devices_.erase(object);
            bluetooth.changed_ = true;
        } else if (std::strcmp(interface, batteryInterface) == 0) {
            const auto found = bluetooth.devices_.find(object);
            if (found != bluetooth.devices_.end()) found->second->battery = -1;
            bluetooth.changed_ = true;
        }
    }
    sd_bus_message_exit_container(signal);
    return 0;
}

// The daemon started or stopped.
int Bluetooth::onOwner(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    const char *name = nullptr, *from = nullptr, *to = nullptr;
    if (sd_bus_message_read(signal, "sss", &name, &from, &to) < 0) return 0;
    bluetooth.reset();
    bluetooth.dropPrompt();
    if (to && *to) bluetooth.fetchAll();
    return 0;
}

int Bluetooth::onConnectDone(sd_bus_message*, void* data, sd_bus_error*) {
    auto& device = *static_cast<Device*>(data);
    device.call = sd_bus_slot_unref(device.call);
    // Success arrives as a Connected change; either way the spinner ends.
    device.owner->changed_ = true;
    return 0;
}

int Bluetooth::onScanDone(sd_bus_message*, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    bluetooth.scanCall_ = sd_bus_slot_unref(bluetooth.scanCall_);
    return 0;
}

// Once paired, a device is connected and trusted so it reconnects by itself.
int Bluetooth::onPairDone(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& device = *static_cast<Device*>(data);
    Bluetooth& bluetooth = *device.owner;
    device.call = sd_bus_slot_unref(device.call);
    const bool failed = sd_bus_message_is_method_error(reply, nullptr);
    // Whatever was asked for this device is over.
    if (bluetooth.prompt_.path == device.path) bluetooth.dropPrompt();
    if (device.pairing && failed) {
        const sd_bus_error* error = sd_bus_message_get_error(reply);
        std::fprintf(stderr, "bluetooth: pairing failed: %s\n", error && error->name ? error->name : "?");
        bluetooth.failed_ = device.path;
    }
    if (device.pairing && !failed) {
        sd_bus_call_method_async(bluetooth.bus_, nullptr, service, device.path.c_str(),
                                 dbus::properties, "Set", nullptr, nullptr, "ssv", deviceInterface,
                                 "Trusted", "b", 1);
        sd_bus_call_method_async(bluetooth.bus_, &device.call, service, device.path.c_str(),
                                 deviceInterface, "Connect", onConnectDone, &device, "");
    }
    device.pairing = false;
    bluetooth.changed_ = true;
    return 0;
}

int Bluetooth::onPowerDone(sd_bus_message*, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    bluetooth.powerCall_ = sd_bus_slot_unref(bluetooth.powerCall_);
    return 0;
}

// ---- The pairing agent --------------------------------------------------------------------

const sd_bus_vtable Bluetooth::agentVtable_[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Release", "", "", onAgentQuiet, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPinCode", "o", "s", onAgent, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPinCode", "os", "", onAgent, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestPasskey", "o", "u", onAgent, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("DisplayPasskey", "ouq", "", onAgent, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestConfirmation", "ou", "", onAgent, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RequestAuthorization", "o", "", onAgent, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("AuthorizeService", "os", "", onAgentQuiet, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Cancel", "", "", onAgentCancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

// "KeyboardDisplay" offers every way of pairing. Not the default agent: it answers only for the
// pairings started from this shell, and leaves the others to whatever else is running.
void Bluetooth::registerAgent() {
    if (!bus_) return;
    sd_bus_call_method_async(bus_, nullptr, service, "/org/bluez", "org.bluez.AgentManager1", "RegisterAgent",
                             nullptr, nullptr, "os", agentPath, "KeyboardDisplay");
}

std::string Bluetooth::nameOf(const std::string& path) const {
    const auto found = devices_.find(path);
    if (found == devices_.end()) return "The device";
    const Device& device = *found->second;
    return !device.alias.empty() ? device.alias : !device.name.empty() ? device.name : "The device";
}

// Says no to a call still waiting, and forgets the prompt.
void Bluetooth::dropPrompt() {
    if (asking_) {
        sd_bus_reply_method_errorf(asking_, "org.bluez.Error.Canceled", "Cancelled");
        asking_ = sd_bus_message_unref(asking_);
    }
    if (prompt_.kind != BluetoothState::Prompt::Kind::None) changed_ = true;
    prompt_ = {};
}

int Bluetooth::onAgentQuiet(sd_bus_message* call, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(call, "");
}

int Bluetooth::onAgentCancel(sd_bus_message* call, void* data, sd_bus_error*) {
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    // BlueZ has given up on the call itself; it needs no answer any more.
    bluetooth.asking_ = sd_bus_message_unref(bluetooth.asking_);
    bluetooth.dropPrompt();
    return sd_bus_reply_method_return(call, "");
}

int Bluetooth::onAgent(sd_bus_message* call, void* data, sd_bus_error*) {
    using Kind = BluetoothState::Prompt::Kind;
    auto& bluetooth = *static_cast<Bluetooth*>(data);
    const std::string member = sd_bus_message_get_member(call);
    const char* path = nullptr;
    if (sd_bus_message_read_basic(call, 'o', &path) < 0 || !path)
        return sd_bus_reply_method_errorf(call, "org.bluez.Error.Rejected", "Bad arguments");
    // One question at a time: a new one replaces what was asked before.
    bluetooth.dropPrompt();
    BluetoothState::Prompt prompt;
    prompt.path = path;
    prompt.name = bluetooth.nameOf(path);
    bool answerNow = false;
    if (member == "DisplayPinCode") {
        const char* code = nullptr;
        sd_bus_message_read_basic(call, 's', &code);
        prompt.kind = Kind::Show;
        prompt.code = code ? dbus::clipped(code, 16) : "";
        answerNow = true;
    } else if (member == "DisplayPasskey") {
        std::uint32_t passkey = 0;
        std::uint16_t entered = 0;
        sd_bus_message_read(call, "uq", &passkey, &entered);
        prompt.kind = Kind::Show;
        prompt.code = std::format("{:06}", passkey % 1000000);
        prompt.entered = entered;
        answerNow = true;
    } else if (member == "RequestConfirmation") {
        std::uint32_t passkey = 0;
        sd_bus_message_read_basic(call, 'u', &passkey);
        prompt.kind = Kind::Confirm;
        prompt.code = std::format("{:06}", passkey % 1000000);
    } else if (member == "RequestAuthorization") {
        prompt.kind = Kind::Authorize;
    } else {
        prompt.kind = Kind::Enter;
        prompt.digits = member == "RequestPasskey";
    }
    std::fprintf(stderr, "bluetooth: %s for %s\n", member.c_str(), path);
    bluetooth.prompt_ = std::move(prompt);
    bluetooth.changed_ = true;
    if (answerNow) return sd_bus_reply_method_return(call, "");
    bluetooth.asking_ = sd_bus_message_ref(call);
    return 1;  // answered later, by answer()
}

void Bluetooth::answer(bool accept, const std::string& typed) {
    using Kind = BluetoothState::Prompt::Kind;
    const Kind kind = prompt_.kind;
    if (kind == Kind::None) return;
    const std::string path = prompt_.path;
    if (!accept) {
        std::fprintf(stderr, "bluetooth: said no\n");
        dropPrompt();
        // Only showing a code leaves nothing to say no to: stop the pairing itself.
        if (kind == Kind::Show && bus_)
            sd_bus_call_method_async(bus_, nullptr, service, path.c_str(), deviceInterface, "CancelPairing", nullptr,
                                     nullptr, "");
        return;
    }
    if (!asking_) return;
    int result = 0;
    if (kind == Kind::Enter && prompt_.digits) {
        char* end = nullptr;
        const unsigned long value = std::strtoul(typed.c_str(), &end, 10);
        if (typed.empty() || *end != 0 || value > 999999) return;  // not a passkey: keep asking
        result = sd_bus_reply_method_return(asking_, "u", static_cast<std::uint32_t>(value));
    } else if (kind == Kind::Enter) {
        if (typed.empty() || typed.size() > 16) return;
        result = sd_bus_reply_method_return(asking_, "s", typed.c_str());
    } else {
        result = sd_bus_reply_method_return(asking_, "");
    }
    std::fprintf(stderr, "bluetooth: said yes%s\n", result < 0 ? " (but the answer was not sent)" : "");
    asking_ = sd_bus_message_unref(asking_);
    // A code typed in or a match confirmed: what is left is BlueZ's to finish.
    prompt_ = {};
    changed_ = true;
}
