#include "links.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <format>
#include <string_view>
#include <utility>

#include "dbus.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr const char* service = "org.freedesktop.NetworkManager";
constexpr const char* rootPath = "/org/freedesktop/NetworkManager";
constexpr const char* managerInterface = "org.freedesktop.NetworkManager";
constexpr const char* deviceInterface = "org.freedesktop.NetworkManager.Device";
constexpr const char* wiredInterface = "org.freedesktop.NetworkManager.Device.Wired";
constexpr const char* activeInterface = "org.freedesktop.NetworkManager.Connection.Active";
constexpr const char* settingsPath = "/org/freedesktop/NetworkManager/Settings";
constexpr const char* settingsInterface = "org.freedesktop.NetworkManager.Settings";
constexpr const char* profileInterface = "org.freedesktop.NetworkManager.Settings.Connection";

constexpr unsigned ethernet = 1;
constexpr unsigned deviceUnmanaged = 10, deviceUnavailable = 20, deviceDisconnected = 30, deviceActivated = 100,
                   deviceDeactivating = 110;
constexpr unsigned activating = 1, activated = 2, deactivating = 3, deactivated = 4;

// "org.freedesktop.NetworkManager.openvpn" -> "OpenVPN"
std::string kindOf(const std::string& type, const std::string& plugin) {
    if (type == "wireguard") return "WireGuard";
    const std::string name = plugin.substr(plugin.find_last_of('.') + 1);
    if (name == "openvpn") return "OpenVPN";
    if (name == "openconnect") return "OpenConnect";
    if (name == "vpnc") return "Cisco VPN";
    if (name == "l2tp") return "L2TP";
    if (name == "pptp") return "PPTP";
    if (name == "strongswan" || name == "libreswan") return "IPsec";
    return "VPN";
}

}  // namespace

const LinksState::Link* LinksState::wired() const {
    for (const Link& link : links)
        if (!link.vpn && link.active) return &link;
    return nullptr;
}

const LinksState::Link* LinksState::vpn() const {
    for (const Link& link : links)
        if (link.vpn && link.active) return &link;
    return nullptr;
}

std::unique_ptr<Links> Links::connect() {
    std::unique_ptr<Links> links(new Links());
    if (sd_bus_open_system(&links->bus_) < 0) return nullptr;
    const auto match = [&](const std::string& rule, sd_bus_message_handler_t handler) {
        return sd_bus_add_match_async(links->bus_, nullptr, ("type='signal'," + rule).c_str(), handler, nullptr, links.get()) >= 0;
    };
    const std::string from = "sender='org.freedesktop.NetworkManager',";
    const std::string changed = "interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'";
    const bool ok =
        match(from + "path_namespace='/org/freedesktop/NetworkManager/Devices'," + changed, onSignal) &&
        match(from + "path_namespace='/org/freedesktop/NetworkManager/ActiveConnection'," + changed, onSignal) &&
        match(from + "interface='org.freedesktop.NetworkManager.Connection.Active',member='StateChanged'", onState) &&
        match(from + "interface='org.freedesktop.DBus.ObjectManager'", onSignal) &&
        match(from + "path='/org/freedesktop/NetworkManager/Settings',interface='org.freedesktop.NetworkManager.Settings'", onSignal) &&
        match(from + "interface='org.freedesktop.NetworkManager.Settings.Connection',member='Updated'", onSignal) &&
        match("sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.NetworkManager'", onSignal);
    if (!ok) return nullptr;
    links->fetch();
    return links;
}

Links::~Links() { sd_bus_flush_close_unref(bus_); }

int Links::timeout() const {
    int wait = dbus::timeout(bus_);
    if (wanted_) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(fetchAt_ - Clock::now()).count();
        const int ms = static_cast<int>(std::max<long long>(0, left));
        wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

bool Links::process() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            bus_ = sd_bus_close_unref(bus_);
            state_ = {};
            return true;
        }
    }
    if (bus_ && wanted_ && Clock::now() >= fetchAt_) fetch();
    return std::exchange(changed_, false);
}

// Signals come in bunches: one read a moment after the first of them covers all.
void Links::soon() {
    if (wanted_) return;
    wanted_ = true;
    fetchAt_ = Clock::now() + 120ms;
}

int Links::onSignal(sd_bus_message* signal, void* data, sd_bus_error*) {
    // Access points come and go all the time, and mean nothing here.
    if (std::string_view(sd_bus_message_get_member(signal)).starts_with("Interfaces")) {
        const char* path = nullptr;
        if (sd_bus_message_read_basic(signal, 'o', &path) > 0 && std::string_view(path).find("/AccessPoint/") != std::string_view::npos)
            return 0;
    }
    static_cast<Links*>(data)->soon();
    return 0;
}

int Links::onState(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& links = *static_cast<Links*>(data);
    std::uint32_t state = 0, reason = 0;
    const char* path = sd_bus_message_get_path(signal);
    if (!path || sd_bus_message_read(signal, "uu", &state, &reason) < 0) return 0;
    links.soon();
    if (state != deactivated) return 0;
    std::string profile;
    for (const Active& active : links.actives_)
        if (active.path == path) profile = active.profile;
    if (profile.empty()) return 0;
    switch (reason) {
        case 4: case 5: case 7: case 8: links.fail(profile, "The VPN service failed"); break;
        case 6: links.fail(profile, "No answer in time"); break;
        case 9: links.fail(profile, "Needs a saved password"); break;
        case 10: links.fail(profile, "Login refused"); break;
        default: break;
    }
    return 0;
}

void Links::fail(const std::string& id, const std::string& why) {
    errors_[id] = why;
    build();
}

void Links::fetch() {
    wanted_ = false;
    sd_bus_message* message = nullptr;
    // Without auto-start: a machine without NetworkManager must not wake it.
    if (sd_bus_message_new_method_call(bus_, &message, service, "/org/freedesktop", "org.freedesktop.DBus.ObjectManager",
                                       "GetManagedObjects") >= 0) {
        sd_bus_message_set_auto_start(message, 0);
        sd_bus_call_async(bus_, nullptr, message, onObjects, this, 0);
        sd_bus_message_unref(message);
    }
    message = nullptr;
    if (sd_bus_message_new_method_call(bus_, &message, service, settingsPath, settingsInterface, "ListConnections") >= 0) {
        sd_bus_message_set_auto_start(message, 0);
        sd_bus_call_async(bus_, nullptr, message, onList, this, 0);
        sd_bus_message_unref(message);
    }
}

int Links::onObjects(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& links = *static_cast<Links*>(data);
    links.devices_.clear();
    links.actives_.clear();
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        links.build();
        return 0;
    }
    if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") < 0) return 0;
    while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
        const char* path = nullptr;
        if (sd_bus_message_read_basic(reply, 'o', &path) <= 0) break;
        Device device;
        Active active;
        device.path = active.path = path;
        if (sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") < 0) break;
        while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
            const char* interface = nullptr;
            if (sd_bus_message_read_basic(reply, 's', &interface) <= 0) break;
            const std::string_view name = interface;
            dbus::readDictionary(reply, [&](std::string_view key) {
                const dbus::Value value = dbus::readVariant(reply);
                const auto number = static_cast<unsigned>(value.number);
                if (name == deviceInterface) {
                    if (key == "DeviceType") device.type = number;
                    if (key == "State") device.state = number;
                    if (key == "Interface") device.interface = value.text;
                    if (key == "Managed") device.managed = number != 0;
                } else if (name == wiredInterface) {
                    if (key == "Speed") device.speed = number;
                    if (key == "Carrier") device.carrier = number != 0;
                } else if (name == activeInterface) {
                    if (key == "Connection") active.profile = value.text;
                    if (key == "State") active.state = number;
                }
            });
            sd_bus_message_exit_container(reply);
        }
        sd_bus_message_exit_container(reply);
        sd_bus_message_exit_container(reply);
        if (device.type == ethernet && device.managed && device.state > deviceUnmanaged) links.devices_.push_back(std::move(device));
        if (!active.profile.empty()) links.actives_.push_back(std::move(active));
    }
    links.build();
    return 0;
}

int Links::onList(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& links = *static_cast<Links*>(data);
    std::vector<std::string> paths;
    if (!sd_bus_message_is_method_error(reply, nullptr) && sd_bus_message_enter_container(reply, 'a', "o") >= 0) {
        const char* path = nullptr;
        while (sd_bus_message_read_basic(reply, 'o', &path) > 0) paths.emplace_back(path);
    }
    std::erase_if(links.profiles_, [&](const Profile& p) { return std::ranges::find(paths, p.path) == paths.end(); });
    for (const std::string& path : paths) {
        auto* pending = new Pending{&links, path};
        sd_bus_slot* slot = nullptr;
        if (sd_bus_call_method_async(links.bus_, &slot, service, path.c_str(), profileInterface, "GetSettings", onProfile, pending, "") < 0) {
            delete pending;
            continue;
        }
        sd_bus_slot_set_destroy_callback(slot, [](void* gone) { delete static_cast<Pending*>(gone); });
        sd_bus_slot_set_floating(slot, 1);
        sd_bus_slot_unref(slot);
    }
    links.build();
    return 0;
}

int Links::onProfile(sd_bus_message* reply, void* data, sd_bus_error*) {
    const Pending& pending = *static_cast<Pending*>(data);
    Links& links = *pending.owner;
    if (sd_bus_message_is_method_error(reply, nullptr)) return 0;
    Profile profile;
    profile.path = pending.path;
    if (sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") < 0) return 0;
    while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
        const char* section = nullptr;
        if (sd_bus_message_read_basic(reply, 's', &section) <= 0) break;
        const std::string_view name = section;
        dbus::readDictionary(reply, [&](std::string_view key) {
            const dbus::Value value = dbus::readVariant(reply);
            if (name == "connection" && key == "id") profile.name = dbus::clipped(value.text, 80);
            if (name == "connection" && key == "type") profile.type = value.text;
            if (name == "vpn" && key == "service-type") profile.service = value.text;
        });
        sd_bus_message_exit_container(reply);
    }
    std::erase_if(links.profiles_, [&](const Profile& p) { return p.path == profile.path; });
    if (profile.type == "vpn" || profile.type == "wireguard") links.profiles_.push_back(std::move(profile));
    links.build();
    return 0;
}

void Links::build() {
    LinksState next;
    for (const Device& device : devices_) {
        LinksState::Link link;
        link.id = device.path;
        link.name = device.interface;
        link.active = device.state == deviceActivated;
        link.busy = device.state > deviceDisconnected && device.state < deviceActivated;
        link.cable = device.carrier && device.state != deviceUnavailable;
        if (link.active && device.speed > 0)
            link.detail = device.speed >= 1000 ? std::format("{:g} Gb/s", device.speed / 1000.0) : std::format("{} Mb/s", device.speed);
        next.links.push_back(std::move(link));
    }
    std::ranges::sort(next.links, {}, &LinksState::Link::name);
    std::ranges::stable_sort(profiles_, [](const Profile& a, const Profile& b) { return a.name < b.name; });
    for (const Profile& profile : profiles_) {
        LinksState::Link link;
        link.id = profile.path;
        link.name = profile.name;
        link.vpn = true;
        link.detail = kindOf(profile.type, profile.service);
        for (const Active& active : actives_) {
            if (active.profile != profile.path) continue;
            link.active |= active.state == activated;
            link.busy |= active.state == activating || active.state == deactivating;
        }
        next.links.push_back(std::move(link));
    }
    for (LinksState::Link& link : next.links) {
        if (link.active) errors_.erase(link.id);
        const auto failed = errors_.find(link.id);
        if (failed != errors_.end() && !link.busy) link.error = failed->second;
    }
    state_ = std::move(next);
    changed_ = true;
}

void Links::call(sd_bus_message* message, const std::string& id) {
    auto* pending = new Pending{this, id};
    sd_bus_slot* slot = nullptr;
    // NetworkManager may ask for the administrator's password first, so this can take a while.
    sd_bus_message_set_allow_interactive_authorization(message, 1);
    if (sd_bus_call_async(bus_, &slot, message, onDone, pending, 120'000'000) < 0) {
        delete pending;
    } else {
        sd_bus_slot_set_destroy_callback(slot, [](void* gone) { delete static_cast<Pending*>(gone); });
        sd_bus_slot_set_floating(slot, 1);
        sd_bus_slot_unref(slot);
    }
    sd_bus_message_unref(message);
}

int Links::onDone(sd_bus_message* reply, void* data, sd_bus_error*) {
    const Pending& pending = *static_cast<Pending*>(data);
    if (const sd_bus_error* error = sd_bus_message_get_error(reply)) {
        std::fprintf(stderr, "network: %s\n", error->message ? error->message : error->name);
        const std::string_view name = error->name ? error->name : "";
        pending.owner->fail(pending.path, name.ends_with("PermissionDenied") ? "Not allowed" : "Couldn't connect");
    }
    pending.owner->soon();
    return 0;
}

void Links::toggle(const std::string& id) {
    if (!bus_) return;
    const auto found = std::ranges::find(state_.links, id, &LinksState::Link::id);
    if (found == state_.links.end()) return;
    errors_.erase(id);
    sd_bus_message* message = nullptr;
    if (found->active || found->busy) {
        if (!found->vpn) {
            if (sd_bus_message_new_method_call(bus_, &message, service, id.c_str(), deviceInterface, "Disconnect") >= 0) call(message, id);
        } else {
            for (const Active& active : actives_) {
                if (active.profile != id || active.state >= deactivating) continue;
                message = nullptr;
                if (sd_bus_message_new_method_call(bus_, &message, service, rootPath, managerInterface, "DeactivateConnection") < 0) continue;
                sd_bus_message_append(message, "o", active.path.c_str());
                call(message, id);
            }
        }
    } else if (sd_bus_message_new_method_call(bus_, &message, service, rootPath, managerInterface, "ActivateConnection") >= 0) {
        // A cable takes whichever profile fits it; a VPN goes over whatever is connected.
        sd_bus_message_append(message, "ooo", found->vpn ? id.c_str() : "/", found->vpn ? "/" : id.c_str(), "/");
        call(message, id);
        found->busy = true;  // until NetworkManager says more
    }
    found->error.clear();
    changed_ = true;
}
