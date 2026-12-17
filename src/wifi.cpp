#include "wifi.hpp"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <optional>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "dbus.hpp"

namespace {

using dbus::readDictionary;
using dbus::readVariant;
using Clock = std::chrono::steady_clock;

constexpr const char* service = "org.freedesktop.NetworkManager";
constexpr const char* rootPath = "/org/freedesktop/NetworkManager";
constexpr const char* settingsPath = "/org/freedesktop/NetworkManager/Settings";
constexpr const char* managerInterface = "org.freedesktop.NetworkManager";
constexpr const char* deviceInterface = "org.freedesktop.NetworkManager.Device";
constexpr const char* wirelessInterface = "org.freedesktop.NetworkManager.Device.Wireless";
constexpr const char* apInterface = "org.freedesktop.NetworkManager.AccessPoint";
constexpr const char* settingsInterface = "org.freedesktop.NetworkManager.Settings";
constexpr const char* profileInterface = "org.freedesktop.NetworkManager.Settings.Connection";

constexpr auto scanEvery = std::chrono::seconds(15);
constexpr auto scanShows = std::chrono::seconds(4);
constexpr auto attemptLimit = std::chrono::seconds(45);

// NetworkManager's device states, the ones that matter here.
constexpr unsigned stateDisconnected = 30, stateNeedAuth = 60, stateActivated = 100,
                   stateFailed = 120;

// AP security flags.
constexpr unsigned keyPsk = 0x100, keyEap = 0x200, keySae = 0x400;

// An SSID is bytes; what is shown has to be valid UTF-8.
std::string printable(const std::string& raw) {
    std::string out;
    for (std::size_t i = 0; i < raw.size();) {
        const unsigned char c = static_cast<unsigned char>(raw[i]);
        std::size_t length = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 0;
        bool valid = length > 0 && i + length <= raw.size();
        for (std::size_t k = 1; valid && k < length; ++k)
            valid = (static_cast<unsigned char>(raw[i + k]) & 0xc0) == 0x80;
        if (valid && c >= 0x20 && c != 0x7f) {
            out.append(raw, i, length);
            i += length;
        } else {
            out += '?';
            i += valid ? length : 1;
        }
        if (out.size() > 96) break;
    }
    return out;
}

// Reads a variant holding a byte array.
std::string readBytes(sd_bus_message* message) {
    std::string bytes;
    if (sd_bus_message_enter_container(message, 'v', "ay") < 0) return bytes;
    const void* data = nullptr;
    std::size_t size = 0;
    if (sd_bus_message_read_array(message, 'y', &data, &size) >= 0 && data)
        bytes.assign(static_cast<const char*>(data), std::min<std::size_t>(size, 64));
    sd_bus_message_exit_container(message);
    return bytes;
}

int bucketOf(int strength) { return std::clamp(strength, 0, 100) / 25; }

void addString(sd_bus_message* m, const char* key, const char* value) {
    sd_bus_message_open_container(m, 'e', "sv");
    sd_bus_message_append(m, "s", key);
    sd_bus_message_append(m, "v", "s", value);
    sd_bus_message_close_container(m);
}

void addBytes(sd_bus_message* m, const char* key, const std::string& bytes) {
    sd_bus_message_open_container(m, 'e', "sv");
    sd_bus_message_append(m, "s", key);
    sd_bus_message_open_container(m, 'v', "ay");
    sd_bus_message_append_array(m, 'y', bytes.data(), bytes.size());
    sd_bus_message_close_container(m);
    sd_bus_message_close_container(m);
}

}  // namespace

const WifiState::Network* WifiState::active() const {
    for (const Network& network : networks)
        if (network.active) return &network;
    return nullptr;
}

const WifiState::Network* WifiState::connecting() const {
    for (const Network& network : networks)
        if (network.busy) return &network;
    return nullptr;
}

std::unique_ptr<Wifi> Wifi::connect() {
    std::unique_ptr<Wifi> wifi(new Wifi());
    try {
        wifi->setUp();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "wifi unavailable: %s\n", error.what());
        return nullptr;
    }
    return wifi;
}

void Wifi::setUp() {
    const auto check = [](int result, const char* what) {
        if (result < 0)
            throw std::runtime_error(std::string(what) + ": " + std::strerror(-result));
    };
    check(sd_bus_open_system(&bus_), "connecting to the system bus");

    const auto match = [&](const char* rule, sd_bus_message_handler_t handler) {
        sd_bus_slot* slot = nullptr;
        check(sd_bus_add_match(bus_, &slot, rule, handler, this), "subscribing to signals");
        matches_.push_back(slot);
    };
    match("type='signal',sender='org.freedesktop.NetworkManager',"
          "path_namespace='/org/freedesktop/NetworkManager',"
          "interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'",
          onChanged);
    match("type='signal',sender='org.freedesktop.NetworkManager',"
          "interface='org.freedesktop.DBus.ObjectManager',member='InterfacesAdded'",
          onAdded);
    match("type='signal',sender='org.freedesktop.NetworkManager',"
          "interface='org.freedesktop.DBus.ObjectManager',member='InterfacesRemoved'",
          onRemoved);
    match("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
          "member='NameOwnerChanged',arg0='org.freedesktop.NetworkManager'",
          onOwner);
    match("type='signal',sender='org.freedesktop.NetworkManager',"
          "path='/org/freedesktop/NetworkManager/Settings',"
          "interface='org.freedesktop.NetworkManager.Settings'",
          onSettingsChanged);
    fetchAll();
    fetchSettings();
}

Wifi::~Wifi() {
    sd_bus_slot_unref(objectsCall_);
    sd_bus_slot_unref(listCall_);
    for (sd_bus_slot* slot : calls_) sd_bus_slot_unref(slot);
    for (sd_bus_slot* slot : matches_) sd_bus_slot_unref(slot);
    sd_bus_flush_close_unref(bus_);
}

int Wifi::fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }

short Wifi::events() const {
    const int events = bus_ ? sd_bus_get_events(bus_) : 0;
    return events > 0 ? static_cast<short>(events) : 0;
}

int Wifi::timeout() const {
    int wait = dbus::timeout(bus_);
    const auto now = Clock::now();
    const auto consider = [&](Clock::time_point when) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(when - now).count();
        const int ms = static_cast<int>(std::clamp<long long>(left, 0, 1'000'000));
        wait = wait < 0 ? ms : std::min(wait, ms);
    };
    if (watching_ && enabled_ && !device_.empty()) consider(nextScan_);
    if (scanning_) consider(scanEnds_);
    if (attempt_.active) consider(attempt_.started + attemptLimit);
    return wait;
}

bool Wifi::process() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            std::fprintf(stderr, "lost the system bus: %s\n", std::strerror(-result));
            reset();
            for (sd_bus_slot* slot : matches_) sd_bus_slot_unref(slot);
            matches_.clear();
            for (sd_bus_slot* slot : calls_) sd_bus_slot_unref(slot);
            calls_.clear();
            objectsCall_ = sd_bus_slot_unref(objectsCall_);
            listCall_ = sd_bus_slot_unref(listCall_);
            bus_ = sd_bus_close_unref(bus_);
        }
    }
    const auto now = Clock::now();
    if (bus_ && watching_ && enabled_ && !device_.empty() && now >= nextScan_) scan();
    if (scanning_ && now >= scanEnds_) {
        scanning_ = false;
        changed_ = true;
    }
    if (attempt_.active && now >= attempt_.started + attemptLimit)
        finish(false, "Couldn't connect in time");
    return std::exchange(changed_, false);
}

void Wifi::fetchAll() {
    sd_bus_slot_unref(std::exchange(objectsCall_, nullptr));
    sd_bus_message* call = nullptr;
    // Without auto-start: a machine without NetworkManager must not wake it.
    if (sd_bus_message_new_method_call(bus_, &call, service, "/org/freedesktop",
                                       "org.freedesktop.DBus.ObjectManager",
                                       "GetManagedObjects") < 0)
        return;
    sd_bus_message_set_auto_start(call, 0);
    sd_bus_call_async(bus_, &objectsCall_, call, onObjects, this, 0);
    sd_bus_message_unref(call);
}

void Wifi::fetchSettings() {
    if (!bus_) return;
    if (listCall_ || profilesPending_ > 0) {
        listAgain_ = true;
        return;
    }
    sd_bus_message* call = nullptr;
    if (sd_bus_message_new_method_call(bus_, &call, service, settingsPath, settingsInterface,
                                       "ListConnections") < 0)
        return;
    sd_bus_message_set_auto_start(call, 0);
    sd_bus_call_async(bus_, &listCall_, call, onList, this, 0);
    sd_bus_message_unref(call);
}

void Wifi::reset() {
    present_ = false;
    enabled_ = false;
    device_.clear();
    deviceState_ = 0;
    activeAp_.clear();
    aps_.clear();
    states_.clear();
    profiles_.clear();
    attempt_ = {};
    scanning_ = false;
    changed_ = true;
}

void Wifi::callAsync(sd_bus_message* call, sd_bus_message_handler_t handler) {
    if (!call) return;
    sd_bus_call_async(bus_, nullptr, call, handler, this, 0);
    sd_bus_message_unref(call);
}

WifiState Wifi::state() const {
    WifiState state;
    state.available = present_ && !device_.empty();
    state.enabled = enabled_;
    state.scanning = scanning_;
    state.error = error_;
    state.errorSsid = errorSsid_;
    if (!state.available || !enabled_) return state;

    std::map<std::string, WifiState::Network> byName;
    for (const auto& [path, ap] : aps_) {
        if (ap.raw.empty()) continue;  // hidden networks cannot be listed
        auto [slot, fresh] = byName.try_emplace(ap.raw);
        WifiState::Network& network = slot->second;
        if (!fresh && network.strength >= ap.strength) {
            if (path == activeAp_) network.active = true;
            continue;
        }
        const bool wasActive = network.active;
        network.ssid = printable(ap.raw);
        network.strength = ap.strength;
        const unsigned keys = ap.wpa | ap.rsn;
        if (keys & (keyPsk | keySae)) network.security = WifiState::Security::Password;
        else if (keys & keyEap) network.security = WifiState::Security::Enterprise;
        else if (ap.flags & 1) network.security = WifiState::Security::Enterprise;  // WEP
        else network.security = WifiState::Security::Open;
        network.active = wasActive;
        if (path == activeAp_) network.active = true;
    }
    for (auto& [raw, network] : byName) {
        network.active = network.active && deviceState_ == stateActivated;
        for (const auto& [path, ssid] : profiles_)
            if (ssid == raw) network.saved = true;
        if (attempt_.active && attempt_.ssid == raw) network.busy = true;
        state.networks.push_back(network);
    }
    std::ranges::stable_sort(state.networks, [](const auto& a, const auto& b) {
        if (a.active != b.active) return a.active;
        if (a.busy != b.busy) return a.busy;
        if (a.saved != b.saved) return a.saved;
        if (a.strength != b.strength) return a.strength > b.strength;
        return a.ssid < b.ssid;
    });
    return state;
}

void Wifi::setEnabled(bool enabled) {
    if (!bus_ || !present_) return;
    sd_bus_message* call = nullptr;
    if (sd_bus_message_new_method_call(bus_, &call, service, rootPath, dbus::properties, "Set") < 0)
        return;
    sd_bus_message_append(call, "ss", managerInterface, "WirelessEnabled");
    sd_bus_message_append(call, "v", "b", enabled ? 1 : 0);
    callAsync(call, onIgnored);
}

void Wifi::setWatching(bool watching) {
    if (watching == watching_) return;
    watching_ = watching;
    if (watching) {
        nextScan_ = Clock::now();  // scans at the next turn of the loop
    }
}

void Wifi::scan() {
    nextScan_ = Clock::now() + scanEvery;
    if (!bus_ || device_.empty()) return;
    sd_bus_message* call = nullptr;
    if (sd_bus_message_new_method_call(bus_, &call, service, device_.c_str(), wirelessInterface,
                                       "RequestScan") < 0)
        return;
    sd_bus_message_append(call, "a{sv}", 0);
    callAsync(call, onIgnored);
    scanning_ = true;
    scanEnds_ = Clock::now() + scanShows;
    changed_ = true;
}

void Wifi::clearError() {
    if (error_.empty()) return;
    error_.clear();
    errorSsid_.clear();
    changed_ = true;
}

void Wifi::finish(bool success, const std::string& why) {
    const Attempt done = std::exchange(attempt_, {});
    changed_ = true;
    if (success) {
        error_.clear();
        errorSsid_.clear();
        return;
    }
    error_ = why;
    errorSsid_ = printable(done.ssid);
    if (!done.created.empty() && bus_) {
        // A profile that never worked would be tried again without asking.
        sd_bus_message* call = nullptr;
        if (sd_bus_message_new_method_call(bus_, &call, service, done.created.c_str(),
                                           profileInterface, "Delete") >= 0)
            callAsync(call, onIgnored);
    }
    if (bus_ && !device_.empty()) {
        sd_bus_message* call = nullptr;
        if (sd_bus_message_new_method_call(bus_, &call, service, device_.c_str(), deviceInterface,
                                           "Disconnect") >= 0)
            callAsync(call, onIgnored);
    }
    fetchSettings();
}

void Wifi::connectTo(const std::string& ssid, const std::string& password) {
    if (!bus_ || device_.empty() || attempt_.active) return;
    // The strongest access point of that name.
    const std::string* apPath = nullptr;
    const AccessPoint* best = nullptr;
    for (const auto& [path, ap] : aps_) {
        if (printable(ap.raw) != ssid) continue;
        if (!best || ap.strength > best->strength) {
            best = &ap;
            apPath = &path;
        }
    }
    if (!best) return;
    const std::string* profile = nullptr;
    for (const auto& [path, raw] : profiles_)
        if (raw == best->raw) profile = &path;

    // Enterprise and WEP networks need things this page cannot ask for. One that
    // was set up elsewhere (nm-connection-editor, nmcli) has a profile, and works.
    const unsigned keys = best->wpa | best->rsn;
    const bool unsupported = !(keys & (keyPsk | keySae)) && ((keys & keyEap) || ((best->flags & 1) && keys == 0));
    if (unsupported && !profile) {
        error_ = "Set this one up with nmcli";
        errorSsid_ = printable(best->raw);
        changed_ = true;
        return;
    }

    error_.clear();
    errorSsid_.clear();
    attempt_ = {true, best->raw, {}, false, Clock::now()};
    sd_bus_message* call = nullptr;
    if (profile && password.empty()) {
        if (sd_bus_message_new_method_call(bus_, &call, service, rootPath, managerInterface,
                                           "ActivateConnection") < 0) {
            attempt_ = {};
            return;
        }
        sd_bus_message_append(call, "ooo", profile->c_str(), device_.c_str(), apPath->c_str());
        callAsync(call, onActivated);
    } else {
        if (sd_bus_message_new_method_call(bus_, &call, service, rootPath, managerInterface,
                                           "AddAndActivateConnection") < 0) {
            attempt_ = {};
            return;
        }
        sd_bus_message_open_container(call, 'a', "{sa{sv}}");
        sd_bus_message_open_container(call, 'e', "sa{sv}");
        sd_bus_message_append(call, "s", "connection");
        sd_bus_message_open_container(call, 'a', "{sv}");
        addString(call, "type", "802-11-wireless");
        addString(call, "id", ssid.c_str());
        sd_bus_message_close_container(call);
        sd_bus_message_close_container(call);
        sd_bus_message_open_container(call, 'e', "sa{sv}");
        sd_bus_message_append(call, "s", "802-11-wireless");
        sd_bus_message_open_container(call, 'a', "{sv}");
        addBytes(call, "ssid", best->raw);
        addString(call, "mode", "infrastructure");
        sd_bus_message_close_container(call);
        sd_bus_message_close_container(call);
        if (!password.empty()) {
            const bool sae = (best->rsn & keySae) && !(keys & keyPsk);
            sd_bus_message_open_container(call, 'e', "sa{sv}");
            sd_bus_message_append(call, "s", "802-11-wireless-security");
            sd_bus_message_open_container(call, 'a', "{sv}");
            addString(call, "key-mgmt", sae ? "sae" : "wpa-psk");
            addString(call, "psk", password.c_str());
            sd_bus_message_close_container(call);
            sd_bus_message_close_container(call);
        }
        sd_bus_message_close_container(call);
        sd_bus_message_append(call, "oo", device_.c_str(), apPath->c_str());
        callAsync(call, onAddedActive);
    }
    changed_ = true;
}

void Wifi::disconnect() {
    if (!bus_ || device_.empty()) return;
    sd_bus_message* call = nullptr;
    if (sd_bus_message_new_method_call(bus_, &call, service, device_.c_str(), deviceInterface,
                                       "Disconnect") >= 0)
        callAsync(call, onIgnored);
}

void Wifi::forget(const std::string& ssid) {
    if (!bus_) return;
    for (const auto& [path, raw] : profiles_) {
        if (printable(raw) != ssid) continue;
        sd_bus_message* call = nullptr;
        if (sd_bus_message_new_method_call(bus_, &call, service, path.c_str(), profileInterface,
                                           "Delete") >= 0)
            callAsync(call, onIgnored);
    }
    if (errorSsid_ == ssid) clearError();
    changed_ = true;
}

// The device's state moved; a failed attempt is told apart from a good one here.
void Wifi::deviceState(unsigned state) {
    const unsigned before = std::exchange(deviceState_, state);
    if (before != state) changed_ = true;
    if (!attempt_.active) return;
    if (state > stateDisconnected && state < stateActivated) attempt_.sawProgress = true;
    if (state == stateActivated) {
        finish(true, {});
    } else if (state == stateNeedAuth) {
        // No agent is answering for a password: what was given did not work.
        finish(false, "Wrong password");
    } else if (state == stateFailed ||
               (state == stateDisconnected && attempt_.sawProgress)) {
        finish(false, "Couldn't connect");
    }
}

// Reads one interface's a{sv} of properties.
void Wifi::apply(const std::string& path, const std::string& interface, sd_bus_message* message) {
    const bool isManager = interface == managerInterface;
    const bool isDevice = interface == deviceInterface;
    const bool isWireless = interface == wirelessInterface;
    const bool isAp = interface == apInterface;
    if (!isManager && !isDevice && !isWireless && !isAp) {
        sd_bus_message_skip(message, "a{sv}");
        return;
    }
    if (isManager) present_ = true;

    AccessPoint* ap = isAp ? &aps_[path] : nullptr;
    bool structural = !isAp;
    std::optional<unsigned> newState;
    readDictionary(message, [&](std::string_view key) {
        if (isAp && key == "Ssid") {
            ap->raw = readBytes(message);
            ap->ssid = printable(ap->raw);
            structural = true;
            return;
        }
        const dbus::Value value = readVariant(message);
        if (isManager) {
            if (key == "WirelessEnabled") enabled_ = value.number != 0;
        } else if (isDevice) {
            if (key == "State") newState = static_cast<unsigned>(value.number);
        } else if (isWireless) {
            if (device_.empty()) device_ = path;
            if (path == device_ && key == "ActiveAccessPoint")
                activeAp_ = value.text == "/" ? std::string{} : value.text;
        } else if (key == "Strength") {
            ap->strength = static_cast<int>(value.number);
        } else if (key == "Flags") {
            ap->flags = static_cast<unsigned>(value.number);
        } else if (key == "WpaFlags") {
            ap->wpa = static_cast<unsigned>(value.number);
        } else if (key == "RsnFlags") {
            ap->rsn = static_cast<unsigned>(value.number);
        }
    });
    if (isWireless && device_.empty()) device_ = path;
    if (newState) {
        states_[path] = *newState;
        if (path == device_) deviceState(*newState);
    }
    if (isWireless && path == device_) {
        const auto known = states_.find(path);
        if (known != states_.end() && deviceState_ != known->second) deviceState(known->second);
    }
    // Signal strength drifts all the time; it only redraws what is looking at it.
    const int bucket = [&] {
        const auto found = aps_.find(activeAp_);
        return found == aps_.end() ? -1 : bucketOf(found->second.strength);
    }();
    if (structural || watching_ || bucket != lastBucket_) changed_ = true;
    lastBucket_ = bucket;
}

void Wifi::remove(const std::string& path, const std::string& interface) {
    if (interface == apInterface) {
        aps_.erase(path);
        if (path == activeAp_) activeAp_.clear();
        changed_ = true;
    } else if (interface == wirelessInterface && path == device_) {
        device_.clear();
        activeAp_.clear();
        aps_.clear();
        changed_ = true;
    } else if (interface == deviceInterface) {
        states_.erase(path);
    }
}

int Wifi::onObjects(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    wifi.objectsCall_ = sd_bus_slot_unref(wifi.objectsCall_);
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        wifi.reset();  // no NetworkManager (yet); NameOwnerChanged will tell
        return 0;
    }
    if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") < 0) return 0;
    while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
        const char* path = nullptr;
        if (sd_bus_message_read_basic(reply, 'o', &path) <= 0) break;
        const std::string object = path;
        if (sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") >= 0) {
            while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
                const char* interface = nullptr;
                if (sd_bus_message_read_basic(reply, 's', &interface) <= 0) break;
                wifi.apply(object, interface, reply);
                sd_bus_message_exit_container(reply);
            }
            sd_bus_message_exit_container(reply);
        }
        sd_bus_message_exit_container(reply);
    }
    wifi.changed_ = true;
    return 0;
}

int Wifi::onChanged(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    const char* path = sd_bus_message_get_path(signal);
    const char* interface = nullptr;
    if (!path || sd_bus_message_read_basic(signal, 's', &interface) < 0) return 0;
    // An access point whose other properties were never seen has no name, and
    // stays unlisted.
    wifi.apply(path, interface, signal);
    return 0;
}

int Wifi::onAdded(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    const char* path = nullptr;
    if (sd_bus_message_read_basic(signal, 'o', &path) < 0) return 0;
    const std::string object = path;
    if (sd_bus_message_enter_container(signal, 'a', "{sa{sv}}") < 0) return 0;
    while (sd_bus_message_enter_container(signal, 'e', "sa{sv}") > 0) {
        const char* interface = nullptr;
        if (sd_bus_message_read_basic(signal, 's', &interface) <= 0) break;
        wifi.apply(object, interface, signal);
        sd_bus_message_exit_container(signal);
    }
    sd_bus_message_exit_container(signal);
    return 0;
}

int Wifi::onRemoved(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    const char* path = nullptr;
    if (sd_bus_message_read_basic(signal, 'o', &path) < 0) return 0;
    const std::string object = path;
    if (sd_bus_message_enter_container(signal, 'a', "s") < 0) return 0;
    const char* interface = nullptr;
    while (sd_bus_message_read_basic(signal, 's', &interface) > 0) wifi.remove(object, interface);
    sd_bus_message_exit_container(signal);
    return 0;
}

int Wifi::onOwner(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    const char *name = nullptr, *from = nullptr, *to = nullptr;
    if (sd_bus_message_read(signal, "sss", &name, &from, &to) < 0) return 0;
    wifi.reset();
    if (to && *to) {
        wifi.fetchAll();
        wifi.fetchSettings();
    }
    return 0;
}

int Wifi::onSettingsChanged(sd_bus_message*, void* data, sd_bus_error*) {
    static_cast<Wifi*>(data)->fetchSettings();
    return 0;
}

// The saved profiles: each one is asked for its settings.
int Wifi::onList(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    wifi.listCall_ = sd_bus_slot_unref(wifi.listCall_);
    if (sd_bus_message_is_method_error(reply, nullptr)) return 0;
    if (sd_bus_message_enter_container(reply, 'a', "o") < 0) return 0;
    wifi.newProfiles_.clear();
    wifi.profilePaths_.clear();
    const char* path = nullptr;
    while (sd_bus_message_read_basic(reply, 'o', &path) > 0)
        wifi.profilePaths_.push_back({&wifi, path});
    sd_bus_message_exit_container(reply);
    wifi.profilesPending_ = static_cast<int>(wifi.profilePaths_.size());
    if (wifi.profilesPending_ == 0) {
        wifi.profiles_.clear();
        wifi.changed_ = true;
        return 0;
    }
    for (Read& profile : wifi.profilePaths_) {
        sd_bus_message* call = nullptr;
        if (sd_bus_message_new_method_call(wifi.bus_, &call, service, profile.path.c_str(),
                                           profileInterface, "GetSettings") < 0) {
            --wifi.profilesPending_;
            continue;
        }
        sd_bus_call_async(wifi.bus_, nullptr, call, onProfile, &profile, 0);
        sd_bus_message_unref(call);
    }
    return 0;
}

// A saved profile's settings. Only Wi-Fi ones with an SSID are kept.
int Wifi::onProfile(sd_bus_message* reply, void* data, sd_bus_error*) {
    const Read& read = *static_cast<Read*>(data);
    const std::string& profile = read.path;
    Wifi& wifi = *read.owner;
    std::string type, ssid;
    if (!sd_bus_message_is_method_error(reply, nullptr) &&
        sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") >= 0) {
        while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
            const char* name = nullptr;
            if (sd_bus_message_read_basic(reply, 's', &name) <= 0) break;
            const std::string section = name;
            readDictionary(reply, [&](std::string_view key) {
                if (section == "connection" && key == "type") {
                    type = readVariant(reply).text;
                } else if (section == "802-11-wireless" && key == "ssid") {
                    ssid = readBytes(reply);
                } else {
                    readVariant(reply);
                }
            });
            sd_bus_message_exit_container(reply);
        }
        sd_bus_message_exit_container(reply);
    }
    if (type == "802-11-wireless" && !ssid.empty()) wifi.newProfiles_[profile] = ssid;
    if (--wifi.profilesPending_ <= 0) {
        wifi.profilesPending_ = 0;
        if (wifi.profiles_ != wifi.newProfiles_) {
            wifi.profiles_ = std::move(wifi.newProfiles_);
            wifi.changed_ = true;
        }
        wifi.newProfiles_.clear();
        if (std::exchange(wifi.listAgain_, false)) wifi.fetchSettings();
    }
    return 0;
}

int Wifi::onActivated(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    if (sd_bus_message_is_method_error(reply, nullptr) && wifi.attempt_.active)
        wifi.finish(false, "Couldn't connect");
    return 0;
}

int Wifi::onAddedActive(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& wifi = *static_cast<Wifi*>(data);
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        if (wifi.attempt_.active) wifi.finish(false, "Couldn't connect");
        return 0;
    }
    const char *profile = nullptr, *active = nullptr;
    if (sd_bus_message_read(reply, "oo", &profile, &active) >= 0 && profile &&
        wifi.attempt_.active)
        wifi.attempt_.created = profile;
    wifi.fetchSettings();
    return 0;
}

int Wifi::onIgnored(sd_bus_message*, void*, sd_bus_error*) { return 0; }
