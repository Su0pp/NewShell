#include "phone.hpp"

#include <sys/random.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <string_view>

#include "dbus.hpp"
#include "deskfiles.hpp"

namespace {

using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;

constexpr const char* service = "org.kde.kdeconnect";
constexpr const char* daemonPath = "/modules/kdeconnect";
constexpr const char* daemonInterface = "org.kde.kdeconnect.daemon";
constexpr const char* deviceInterface = "org.kde.kdeconnect.device";

std::string pathOf(const std::string& id) { return std::string(daemonPath) + "/devices/" + id; }

// Whether something has been paired: then the service has a reason to run. Its autostart entry is not honoured by
// every compositor.
bool everPaired() {
    const char* config = std::getenv("XDG_CONFIG_HOME");
    const char* home = std::getenv("HOME");
    const std::string folder = config && *config ? config : std::string(home ? home : "") + "/.config";
    std::ifstream file(folder + "/kdeconnect/trusted_devices");
    std::string line;
    while (std::getline(file, line))
        if (line.starts_with("[") && line != "[General]") return true;
    return false;
}

// A name's last part, as it is in the address.
std::string shortName(const std::string& uri) {
    const std::string part = uri.substr(uri.rfind('/') + 1);
    std::string out;
    for (std::size_t i = 0; i < part.size(); ++i) {
        if (part[i] == '%' && i + 2 < part.size()) {
            out += static_cast<char>(std::strtol(part.substr(i + 1, 2).c_str(), nullptr, 16));
            i += 2;
        } else {
            out += part[i];
        }
    }
    return out;
}

}  // namespace

const PhoneDevice* PhoneState::main() const {
    const PhoneDevice* best = nullptr;
    const auto worth = [](const PhoneDevice& device) {
        return (device.reachable ? 2 : 0) + (device.kind == "smartphone" || device.kind == "phone" || device.kind == "tablet" ? 1 : 0);
    };
    for (const PhoneDevice& device : devices)
        if (device.pairing == PhoneDevice::Pairing::Paired && (!best || worth(device) > worth(*best))) best = &device;
    return best;
}

const PhoneDevice* PhoneState::find(const std::string& id) const {
    const auto found = std::ranges::find(devices, id, &PhoneDevice::id);
    return found == devices.end() ? nullptr : &*found;
}

std::unique_ptr<Phone> Phone::connect() {
    std::unique_ptr<Phone> phone(new Phone());
    if (sd_bus_open_user(&phone->bus_) < 0) return nullptr;
    // Only what is shown here: its many other signals would wake the shell for nothing.
    for (const char* interface : {"org.kde.kdeconnect.daemon", "org.kde.kdeconnect.device", "org.kde.kdeconnect.device.battery",
                                  "org.kde.kdeconnect.device.connectivity_report"}) {
        const std::string rule = std::string("type='signal',sender='org.kde.kdeconnect',interface='") + interface + "'";
        if (sd_bus_add_match_async(phone->bus_, nullptr, rule.c_str(), onSignal, nullptr, phone.get()) < 0) return nullptr;
    }
    if (sd_bus_add_match_async(phone->bus_, nullptr, "type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.kde.kdeconnect'",
                               onOwner, nullptr, phone.get()) < 0)
        return nullptr;
    Phone* self = phone.get();
    // Is it running? Else, could it be?
    sd_bus_message* ask = nullptr;
    if (sd_bus_message_new_method_call(self->bus_, &ask, dbus::busName, dbus::busPath, dbus::busName, "NameHasOwner") >= 0) {
        sd_bus_message_append(ask, "s", service);
        self->call(ask, [self](sd_bus_message* reply, const char* error) {
            int there = 0;
            if (error || sd_bus_message_read(reply, "b", &there) < 0 || !there) return;
            self->state_.installed = self->state_.running = true;
            self->changed_ = true;
            self->fetch();
        });
    }
    if (sd_bus_message_new_method_call(self->bus_, &ask, dbus::busName, dbus::busPath, dbus::busName, "ListActivatableNames") >= 0) {
        self->call(ask, [self](sd_bus_message* reply, const char* error) {
            if (error || sd_bus_message_enter_container(reply, 'a', "s") < 0) return;
            const char* name = nullptr;
            while (sd_bus_message_read_basic(reply, 's', &name) > 0) {
                if (std::string_view(name) != service) continue;
                self->state_.installed = true;
                self->changed_ = true;
                if (!self->state_.running && everPaired()) self->start();
            }
        });
    }
    return phone;
}

Phone::~Phone() {
    sd_bus_slot_unref(dialog_);
    sd_bus_flush_close_unref(bus_);
}

int Phone::timeout() const {
    int wait = dbus::timeout(bus_);
    if (wanted_) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(fetchAt_ - Clock::now()).count();
        const int ms = static_cast<int>(std::max<long long>(0, left));
        wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

bool Phone::process() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            sd_bus_slot_unref(std::exchange(dialog_, nullptr));
            bus_ = sd_bus_close_unref(bus_);
            state_ = {};
            return true;
        }
    }
    if (bus_ && wanted_ && Clock::now() >= fetchAt_) fetch();
    return std::exchange(changed_, false);
}

// ---- Calls ---------------------------------------------------------------------------------

sd_bus_message* Phone::message(const std::string& path, const char* interface, const char* member) {
    sd_bus_message* message = nullptr;
    if (!bus_ || sd_bus_message_new_method_call(bus_, &message, service, path.c_str(), interface, member) < 0) return nullptr;
    sd_bus_message_set_auto_start(message, 0);  // asking how things are must not start it
    return message;
}

int Phone::onReply(sd_bus_message* reply, void* data, sd_bus_error*) {
    const auto& handle = *static_cast<Reply*>(data);
    const sd_bus_error* error = sd_bus_message_get_error(reply);
    if (handle) handle(reply, error ? (error->message && *error->message ? error->message : error->name) : nullptr);
    return 0;
}

// Takes the message.
void Phone::call(sd_bus_message* message, Reply reply, std::uint64_t patience) {
    if (!message) return;
    auto* handle = new Reply(std::move(reply));
    sd_bus_slot* slot = nullptr;
    const int sent = bus_ ? sd_bus_call_async(bus_, &slot, message, onReply, handle, patience) : -1;
    sd_bus_message_unref(message);
    if (sent < 0) {
        delete handle;
        return;
    }
    // The handler goes with the call, whether an answer comes or not.
    sd_bus_slot_set_destroy_callback(slot, [](void* data) { delete static_cast<Reply*>(data); });
    sd_bus_slot_set_floating(slot, 1);
    sd_bus_slot_unref(slot);
}

void Phone::device(const std::string& id, const char* plugin, const char* member, Reply reply) {
    const std::string path = pathOf(id) + (*plugin ? "/" + std::string(plugin) : "");
    const std::string interface = std::string(deviceInterface) + (*plugin ? "." + std::string(plugin) : "");
    call(message(path, interface.c_str(), member), std::move(reply));
}

std::string Phone::nameOf(const std::string& id) const {
    const PhoneDevice* device = state_.find(id);
    return device && !device->name.empty() ? device->name : "the device";
}

void Phone::failed(const std::string& title, const char* error) { happened_.push_back({title, dbus::clipped(error, 120), "", true}); }

// ---- What there is ---------------------------------------------------------------------------

int Phone::onSignal(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& self = *static_cast<Phone*>(data);
    if (std::string_view(sd_bus_message_get_member(signal)) == "pairingFailed") {
        const char* why = nullptr;
        if (sd_bus_message_read(signal, "s", &why) >= 0) {
            const std::string path = sd_bus_message_get_path(signal);
            self.failed("Not paired with " + self.nameOf(path.substr(path.rfind('/') + 1)), why);
        }
    }
    // They come in groups: a device that appears brings its plugins, battery and network one after another.
    self.soon(150ms);
    return 0;
}

int Phone::onOwner(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& self = *static_cast<Phone*>(data);
    const char *name = nullptr, *before = nullptr, *now = nullptr;
    if (sd_bus_message_read(signal, "sss", &name, &before, &now) < 0) return 0;
    self.state_.running = *now != '\0';
    self.starting_ = false;
    self.changed_ = true;
    if (self.state_.running) {
        self.state_.installed = true;
        self.soon(150ms);
    } else {
        self.state_.devices.clear();
    }
    return 0;
}

void Phone::start() {
    if (!bus_ || state_.running || starting_ || !state_.installed) return;
    starting_ = true;
    sd_bus_message* start = nullptr;
    if (sd_bus_message_new_method_call(bus_, &start, dbus::busName, dbus::busPath, dbus::busName, "StartServiceByName") < 0) return;
    sd_bus_message_append(start, "su", service, 0u);
    call(start, [this](sd_bus_message*, const char* error) {
        starting_ = false;
        if (error) failed("KDE Connect did not start", error);
    });
}

void Phone::refresh() {
    if (!state_.running) return start();
    call(message(daemonPath, daemonInterface, "forceOnNetworkChange"));
}

void Phone::soon(std::chrono::milliseconds wait) {
    if (wanted_) return;
    wanted_ = true;
    fetchAt_ = Clock::now() + wait;
}

void Phone::fetch() {
    wanted_ = false;
    if (!state_.running) return;
    const unsigned round = ++round_;
    next_.clear();
    waiting_ = 1;
    sd_bus_message* ask = message(daemonPath, daemonInterface, "devices");
    if (!ask) return;
    sd_bus_message_append(ask, "bb", 0, 0);
    call(ask, [this, round](sd_bus_message* reply, const char* error) {
        if (round != round_) return;
        if (!error && sd_bus_message_enter_container(reply, 'a', "s") >= 0) {
            const char* id = nullptr;
            std::vector<std::string> ids;
            while (sd_bus_message_read_basic(reply, 's', &id) > 0)
                if (sd_bus_object_path_is_valid(pathOf(id).c_str())) ids.emplace_back(id);
            for (const std::string& one : ids) fetchDevice(one, round);
        }
        answered(round);
    });
}

void Phone::fetchDevice(const std::string& id, unsigned round) {
    next_[id].id = id;
    const std::string path = pathOf(id);
    // `then` fills in a part of the device, if this is still the round that asked.
    const auto ask = [&](sd_bus_message* question, std::function<void(sd_bus_message*, PhoneDevice&)> then) {
        if (!question) return;
        ++waiting_;
        call(question, [this, id, round, then = std::move(then)](sd_bus_message* reply, const char* error) {
            if (round != round_) return;
            if (!error) then(reply, next_[id]);
            answered(round);
        });
    };
    const auto all = [&](const std::string& of, const char* interface, std::function<void(PhoneDevice&, std::string_view, const dbus::Value&)> take) {
        sd_bus_message* question = message(of, dbus::properties, "GetAll");
        if (question) sd_bus_message_append(question, "s", interface);
        ask(question, [take = std::move(take)](sd_bus_message* reply, PhoneDevice& device) {
            dbus::readDictionary(reply, [&](std::string_view key) { take(device, key, dbus::readVariant(reply)); });
        });
    };
    all(path, deviceInterface, [](PhoneDevice& device, std::string_view key, const dbus::Value& value) {
        if (key == "name") device.name = dbus::clipped(value.text, 80);
        if (key == "type") device.kind = value.text;
        if (key == "isReachable") device.reachable = value.number != 0;
        if (key == "verificationKey") device.key = value.text;
        if (key == "pairState") device.pairing = static_cast<PhoneDevice::Pairing>(std::clamp(static_cast<int>(value.number), 0, 3));
    });
    ask(message(path, deviceInterface, "loadedPlugins"), [](sd_bus_message* reply, PhoneDevice& device) {
        if (sd_bus_message_enter_container(reply, 'a', "s") < 0) return;
        const char* plugin = nullptr;
        while (sd_bus_message_read_basic(reply, 's', &plugin) > 0) {
            const std::string_view name = plugin;
            device.rings |= name == "kdeconnect_findmyphone";
            device.takesFiles |= name == "kdeconnect_share";
            device.takesClipboard |= name == "kdeconnect_clipboard";
            device.browses |= name == "kdeconnect_sftp";
        }
    });
    // Older versions have it as a method, and as bytes.
    ask(message(path, deviceInterface, "verificationKey"), [](sd_bus_message* reply, PhoneDevice& device) {
        if (!device.key.empty()) return;
        const char* text = nullptr;
        const void* bytes = nullptr;
        std::size_t size = 0;
        if (sd_bus_message_has_signature(reply, "s") > 0) {
            if (sd_bus_message_read(reply, "s", &text) > 0) device.key = text;
        } else if (sd_bus_message_read_array(reply, 'y', &bytes, &size) > 0) {
            // All of a long one is more than anybody compares; the phone shows its beginning.
            device.key.assign(static_cast<const char*>(bytes), std::min<std::size_t>(size, 8));
            for (char& c : device.key) c = static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
        }
    });
    // These are there while it is connected; an error only means that it says nothing about them.
    all(path + "/battery", "org.kde.kdeconnect.device.battery", [](PhoneDevice& device, std::string_view key, const dbus::Value& value) {
        if (key == "charge") device.battery = value.number >= 0 && value.number <= 100 ? static_cast<int>(value.number) : -1;
        if (key == "isCharging") device.charging = value.number != 0;
    });
    all(path + "/connectivity_report", "org.kde.kdeconnect.device.connectivity_report", [](PhoneDevice& device, std::string_view key, const dbus::Value& value) {
        if (key == "cellularNetworkType" && value.text != "Unknown") device.network = value.text;
    });
}

void Phone::answered(unsigned round) {
    if (round != round_ || --waiting_ > 0) return;
    std::vector<PhoneDevice> devices;
    for (auto& [id, device] : next_) {
        if (device.name.empty()) continue;  // gone meanwhile
        if (!device.reachable && device.pairing != PhoneDevice::Pairing::Paired) continue;
        if (!device.connected()) device.battery = -1;
        devices.push_back(std::move(device));
    }
    next_.clear();
    const auto place = [](const PhoneDevice& device) {
        if (device.pairing == PhoneDevice::Pairing::Asks) return 0;
        if (device.connected()) return 1;
        return device.pairing == PhoneDevice::Pairing::Paired ? 2 : 3;
    };
    std::ranges::sort(devices, [&](const PhoneDevice& a, const PhoneDevice& b) {
        return place(a) != place(b) ? place(a) < place(b) : a.name != b.name ? a.name < b.name : a.id < b.id;
    });
    if (devices == state_.devices) return;
    state_.devices = std::move(devices);
    changed_ = true;
}

// ---- What can be done --------------------------------------------------------------------------

void Phone::pair(const std::string& id) {
    device(id, "", "requestPairing", [this](sd_bus_message*, const char* error) {
        if (error) failed("Could not pair", error);
        soon(50ms);
    });
}

void Phone::accept(const std::string& id) {
    device(id, "", "acceptPairing", [this](sd_bus_message*, const char*) { soon(50ms); });
}

void Phone::cancel(const std::string& id) {
    device(id, "", "cancelPairing", [this](sd_bus_message*, const char*) { soon(50ms); });
}

void Phone::unpair(const std::string& id) {
    device(id, "", "unpair", [this](sd_bus_message*, const char*) { soon(50ms); });
}

void Phone::ring(const std::string& id) {
    device(id, "findmyphone", "ring", [this, name = nameOf(id)](sd_bus_message*, const char* error) {
        if (error) failed("Could not ring " + name, error);
        else happened_.push_back({"Ringing " + name, "It rings until you stop it there", "", false});
    });
}

void Phone::sendClipboard(const std::string& id) {
    device(id, "clipboard", "sendClipboard", [this, name = nameOf(id)](sd_bus_message*, const char* error) {
        if (error) failed("Clipboard not sent", error);
        else happened_.push_back({"Clipboard sent", "To " + name, "", false});
    });
}

void Phone::send(const std::string& id, const std::vector<std::string>& uris) {
    if (uris.empty()) return;
    const std::string name = nameOf(id);
    const std::string what = uris.size() == 1 ? shortName(uris.front()) : std::to_string(uris.size()) + " files";
    for (std::size_t i = 0; i < uris.size(); ++i) {
        sd_bus_message* share = message(pathOf(id) + "/share", "org.kde.kdeconnect.device.share", "shareUrl");
        if (!share) return;
        sd_bus_message_append(share, "s", uris[i].c_str());
        call(share, [this, name, what, last = i + 1 == uris.size()](sd_bus_message*, const char* error) {
            if (last && error) failed("Not sent to " + name, error);
            else if (last) happened_.push_back({"Sending to " + name, dbus::clipped(what, 80), "", false});
        });
    }
}

void Phone::sendPaths(const std::string& id, const std::vector<std::string>& paths) {
    std::vector<std::string> uris;
    for (const std::string& path : paths) uris.push_back(fileUri(path));
    send(id, uris);
}

void Phone::chooseFiles(const std::string& id) {
    const char* unique = nullptr;
    if (!bus_ || sd_bus_get_unique_name(bus_, &unique) < 0) return;
    // The answer comes as a signal on an object whose name follows from ours; listen before asking.
    std::string sender = unique + 1;
    std::ranges::replace(sender, '.', '_');
    unsigned number = 0;
    [[maybe_unused]] const ssize_t got = getrandom(&number, sizeof number, 0);
    const std::string token = std::format("newshell{}", number);
    const std::string rule = "type='signal',interface='org.freedesktop.portal.Request',member='Response',path='/org/freedesktop/portal/desktop/request/" + sender + "/" + token + "'";
    sd_bus_slot_unref(std::exchange(dialog_, nullptr));
    dialogFor_ = id;
    if (sd_bus_add_match_async(bus_, &dialog_, rule.c_str(), onChosen, nullptr, this) < 0) return;
    sd_bus_message* open = nullptr;
    if (sd_bus_message_new_method_call(bus_, &open, "org.freedesktop.portal.Desktop", "/org/freedesktop/portal/desktop", "org.freedesktop.portal.FileChooser", "OpenFile") < 0) return;
    const std::string title = "Send to " + nameOf(id);
    sd_bus_message_append(open, "ssa{sv}", "", title.c_str(), 3, "handle_token", "s", token.c_str(), "multiple", "b", 1, "accept_label", "s", "Send");
    call(open, [this](sd_bus_message*, const char* error) {
        if (!error) return;
        sd_bus_slot_unref(std::exchange(dialog_, nullptr));
        failed("No file dialog", "Install xdg-desktop-portal-gtk, or another portal with one");
    });
}

int Phone::onChosen(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& self = *static_cast<Phone*>(data);
    std::uint32_t outcome = 1;
    std::vector<std::string> uris;
    if (sd_bus_message_read(signal, "u", &outcome) >= 0 && outcome == 0) {
        dbus::readDictionary(signal, [&](std::string_view key) {
            if (key != "uris") {
                sd_bus_message_skip(signal, "v");
                return;
            }
            if (sd_bus_message_enter_container(signal, 'v', "as") < 0) return;
            if (sd_bus_message_enter_container(signal, 'a', "s") >= 0) {
                const char* uri = nullptr;
                while (sd_bus_message_read_basic(signal, 's', &uri) > 0) uris.emplace_back(uri);
                sd_bus_message_exit_container(signal);
            }
            sd_bus_message_exit_container(signal);
        });
    }
    self.send(self.dialogFor_, uris);
    return 0;
}

void Phone::browse(const std::string& id) {
    const std::string name = nameOf(id);
    happened_.push_back({"Opening the files of " + name, "This can take a few seconds", "", false});
    call(message(pathOf(id) + "/sftp", "org.kde.kdeconnect.device.sftp", "mountAndWait"), [this, id, name](sd_bus_message* reply, const char* error) {
        int mounted = 0;
        if (error || sd_bus_message_read(reply, "b", &mounted) < 0 || !mounted) {
            device(id, "sftp", "getMountError", [this, name](sd_bus_message* why, const char* none) {
                const char* text = "";
                if (!none) sd_bus_message_read(why, "s", &text);
                failed("Could not open the files of " + name, *text ? text : "KDE Connect needs sshfs for this");
            });
            return;
        }
        device(id, "sftp", "getDirectories", [this, id, name](sd_bus_message* list, const char* none) {
            std::string folder;
            if (!none)
                dbus::readDictionary(list, [&](std::string_view key) {
                    if (folder.empty()) folder = key;
                    sd_bus_message_skip(list, "v");
                });
            if (!folder.empty()) {
                happened_.push_back({"", "", folder, false});
                return;
            }
            device(id, "sftp", "mountPoint", [this, name](sd_bus_message* point, const char* wrong) {
                const char* path = "";
                if (!wrong) sd_bus_message_read(point, "s", &path);
                if (*path) happened_.push_back({"", "", path, false});
                else failed("Could not open the files of " + name, "KDE Connect did not say where they are");
            });
        });
    }, 40'000'000);
}
