#include "drives.hpp"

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

constexpr const char* service = "org.freedesktop.UDisks2";
constexpr const char* blockInterface = "org.freedesktop.UDisks2.Block";
constexpr const char* filesystemInterface = "org.freedesktop.UDisks2.Filesystem";
constexpr const char* encryptedInterface = "org.freedesktop.UDisks2.Encrypted";
constexpr const char* driveInterface = "org.freedesktop.UDisks2.Drive";

// Writing out what is still in memory can take minutes on a slow stick.
constexpr std::uint64_t patience = 15ull * 60 * 1'000'000;

// The first of an array of NUL-terminated byte strings in a variant.
std::string readFirstPath(sd_bus_message* message) {
    std::string first;
    if (sd_bus_message_enter_container(message, 'v', "aay") < 0) return first;
    if (sd_bus_message_enter_container(message, 'a', "ay") >= 0) {
        const void* data = nullptr;
        std::size_t size = 0;
        while (sd_bus_message_read_array(message, 'y', &data, &size) > 0)
            if (first.empty() && size > 0) first.assign(static_cast<const char*>(data), strnlen(static_cast<const char*>(data), size));
        sd_bus_message_exit_container(message);
    }
    sd_bus_message_exit_container(message);
    return first;
}

}  // namespace

std::string driveSize(std::uint64_t bytes) {
    const double gb = static_cast<double>(bytes) / 1e9;
    if (gb >= 1000) return std::format("{:.1f} TB", gb / 1000);
    if (gb >= 10) return std::format("{:.0f} GB", gb);
    if (gb >= 1) return std::format("{:.1f} GB", gb);
    return std::format("{:.0f} MB", static_cast<double>(bytes) / 1e6);
}

std::unique_ptr<Drives> Drives::connect() {
    std::unique_ptr<Drives> drives(new Drives());
    if (sd_bus_open_system(&drives->bus_) < 0) return nullptr;
    const auto match = [&](const char* rule) {
        return sd_bus_add_match_async(drives->bus_, nullptr, rule, onSignal, nullptr, drives.get()) >= 0;
    };
    if (!match("type='signal',sender='org.freedesktop.UDisks2',interface='org.freedesktop.DBus.ObjectManager'") ||
        !match("type='signal',sender='org.freedesktop.UDisks2',interface='org.freedesktop.DBus.Properties',member='PropertiesChanged'") ||
        !match("type='signal',sender='org.freedesktop.DBus',member='NameOwnerChanged',arg0='org.freedesktop.UDisks2'"))
        return nullptr;
    drives->fetch();
    return drives;
}

Drives::~Drives() { sd_bus_flush_close_unref(bus_); }

int Drives::timeout() const {
    int wait = dbus::timeout(bus_);
    if (wanted_) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(fetchAt_ - Clock::now()).count();
        const int ms = static_cast<int>(std::max<long long>(0, left));
        wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

bool Drives::process() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            bus_ = sd_bus_close_unref(bus_);
            volumes_.clear();
            return true;
        }
    }
    if (bus_ && wanted_ && Clock::now() >= fetchAt_) fetch();
    return std::exchange(changed_, false);
}

void Drives::soon(std::chrono::milliseconds wait) {
    if (wanted_) return;
    wanted_ = true;
    fetchAt_ = Clock::now() + wait;
}

int Drives::onSignal(sd_bus_message* signal, void* data, sd_bus_error*) {
    if (std::string_view(sd_bus_message_get_member(signal)) == "PropertiesChanged") {
        // Disks report their health now and then; only blocks, their mounts and drives matter.
        const char* interface = nullptr;
        if (sd_bus_message_read_basic(signal, 's', &interface) > 0) {
            const std::string_view name = interface;
            if (name != blockInterface && name != filesystemInterface && name != driveInterface && name != encryptedInterface) return 0;
        }
    }
    // A stick appears as a drive, a disk and its partitions, one after another.
    static_cast<Drives*>(data)->soon(300ms);
    return 0;
}

void Drives::fetch() {
    wanted_ = false;
    // This may start UDisks, which is wanted: otherwise nobody would tell when something is plugged in.
    sd_bus_call_method_async(bus_, nullptr, service, "/org/freedesktop/UDisks2", "org.freedesktop.DBus.ObjectManager",
                             "GetManagedObjects", onObjects, this, "");
}

std::string Drives::nameOf(const std::string& drive) const {
    const auto found = names_.find(drive);
    return found == names_.end() || found->second.empty() ? "Drive" : found->second;
}

int Drives::onObjects(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& self = *static_cast<Drives*>(data);
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        if (self.first_) std::fprintf(stderr, "drives: UDisks is not there; sticks are not announced\n");
        self.first_ = false;
        self.volumes_.clear();
        self.changed_ = true;
        return 0;
    }
    struct Block {
        std::string path, drive, label, backing, mount;
        std::uint64_t size = 0;
        bool ignore = false, system = false, filesystem = false, encrypted = false;
    };
    std::vector<Block> blocks;
    self.drives_.clear();
    if (sd_bus_message_enter_container(reply, 'a', "{oa{sa{sv}}}") < 0) return 0;
    while (sd_bus_message_enter_container(reply, 'e', "oa{sa{sv}}") > 0) {
        const char* path = nullptr;
        if (sd_bus_message_read_basic(reply, 'o', &path) <= 0) break;
        Block block;
        Drive drive;
        std::string vendor, model;
        bool isBlock = false, isDrive = false;
        block.path = path;
        if (sd_bus_message_enter_container(reply, 'a', "{sa{sv}}") < 0) break;
        while (sd_bus_message_enter_container(reply, 'e', "sa{sv}") > 0) {
            const char* interface = nullptr;
            if (sd_bus_message_read_basic(reply, 's', &interface) <= 0) break;
            const std::string_view name = interface;
            isBlock |= name == blockInterface;
            isDrive |= name == driveInterface;
            block.filesystem |= name == filesystemInterface;
            block.encrypted |= name == encryptedInterface;
            dbus::readDictionary(reply, [&](std::string_view key) {
                if (name == filesystemInterface && key == "MountPoints") {
                    block.mount = readFirstPath(reply);
                    return;
                }
                const dbus::Value value = dbus::readVariant(reply);
                const bool yes = value.number != 0;
                if (name == blockInterface) {
                    if (key == "Drive") block.drive = value.text;
                    if (key == "IdLabel" || (key == "HintName" && block.label.empty())) block.label = value.text;
                    if (key == "CryptoBackingDevice" && value.text != "/") block.backing = value.text;
                    if (key == "Size") block.size = static_cast<std::uint64_t>(value.number);
                    if (key == "HintIgnore") block.ignore = yes;
                    if (key == "HintSystem") block.system = yes;
                } else if (name == driveInterface) {
                    if (key == "Vendor") vendor = value.text;
                    if (key == "Model") model = value.text;
                    if (key == "ConnectionBus") drive.usb = value.text == "usb" || value.text == "sdio";
                    if (key == "Removable") drive.removable = yes;
                    if (key == "Optical") drive.optical = yes;
                    if (key == "Ejectable") drive.ejectable = yes;
                    if (key == "CanPowerOff") drive.canPowerOff = yes;
                }
            });
            sd_bus_message_exit_container(reply);
        }
        sd_bus_message_exit_container(reply);
        sd_bus_message_exit_container(reply);
        if (isBlock) blocks.push_back(std::move(block));
        if (isDrive) {
            drive.name = dbus::clipped(vendor.empty() || model.starts_with(vendor) ? model : model.empty() ? vendor : vendor + " " + model, 60);
            self.names_[path] = drive.name;
            self.drives_[path] = std::move(drive);
        }
    }

    // An opened encrypted volume is a block of its own that names the one it came from.
    self.opened_.clear();
    std::map<std::string, const Block*> byPath;
    for (const Block& block : blocks) byPath[block.path] = &block;
    std::vector<Volume> volumes;
    for (const Block& block : blocks) {
        const Block* base = &block;
        if (!block.backing.empty()) {
            self.opened_[block.backing] = block.path;
            if (const auto under = byPath.find(block.backing); under != byPath.end()) base = under->second;
        }
        const auto drive = self.drives_.find(base->drive);
        if (drive == self.drives_.end() || block.ignore || base->ignore || base->system) continue;
        if (!drive->second.usb && !drive->second.removable) continue;
        if (!block.filesystem && !block.encrypted) continue;
        Volume volume;
        volume.id = block.path;
        volume.drive = base->drive;
        volume.name = !block.label.empty() ? dbus::clipped(block.label, 60) : self.nameOf(base->drive);
        volume.mount = block.mount;
        volume.size = block.size;
        volume.locked = block.encrypted && !block.filesystem;
        volumes.push_back(std::move(volume));
    }
    std::erase_if(volumes, [&](const Volume& v) { return v.locked && self.opened_.contains(v.id); });
    std::ranges::sort(volumes, {}, &Volume::id);

    std::set<std::string> now;
    for (const Volume& volume : volumes) {
        if (!now.insert(volume.drive).second) continue;
        if (self.known_.contains(volume.drive) || self.first_) continue;
        std::uint64_t total = 0;
        int count = 0;
        for (const Volume& other : volumes)
            if (other.drive == volume.drive) {
                total += other.size;
                ++count;
            }
        std::string detail = driveSize(total);
        if (count > 1) detail += std::format(" \u00b7 {} volumes", count);
        else if (volume.name != self.nameOf(volume.drive)) detail += " \u00b7 " + volume.name;
        if (volume.locked) detail += " \u00b7 encrypted";
        std::fprintf(stderr, "drives: %s arrived\n", self.nameOf(volume.drive).c_str());
        self.events_.push_back({Event::Kind::Arrived, volume.drive, self.nameOf(volume.drive), detail, volume.id});
    }
    for (const std::string& gone : self.known_)
        if (!now.contains(gone)) self.events_.push_back({Event::Kind::Left, gone, self.nameOf(gone), {}, {}});
    self.known_ = std::move(now);
    self.volumes_ = std::move(volumes);
    for (Volume& volume : self.volumes_) volume.busy = self.mounting_.contains(volume.id) || self.jobs_.contains(volume.drive);
    self.first_ = false;
    self.changed_ = true;
    return 0;
}

void Drives::open(const std::string& id, bool quiet) {
    if (!bus_ || mounting_.contains(id)) return;
    const auto found = std::ranges::find(volumes_, id, &Volume::id);
    if (found == volumes_.end() || jobs_.contains(found->drive)) return;
    if (!found->mount.empty()) {
        if (!quiet) events_.push_back({Event::Kind::Open, found->drive, found->name, found->mount, id});
        changed_ = true;
        return;
    }
    if (found->locked) {
        if (!quiet) events_.push_back({Event::Kind::Failed, found->drive, found->name, "It is encrypted: unlock it in the file manager", id});
        changed_ = true;
        return;
    }
    sd_bus_message* call = nullptr;
    if (sd_bus_message_new_method_call(bus_, &call, service, id.c_str(), filesystemInterface, "Mount") < 0) return;
    sd_bus_message_append(call, "a{sv}", 0);
    sd_bus_message_set_allow_interactive_authorization(call, 1);
    auto* pending = new Call{this, id, quiet};
    sd_bus_slot* slot = nullptr;
    if (sd_bus_call_async(bus_, &slot, call, onMounted, pending, patience) < 0) {
        delete pending;
    } else {
        sd_bus_slot_set_destroy_callback(slot, [](void* gone) { delete static_cast<Call*>(gone); });
        sd_bus_slot_set_floating(slot, 1);
        sd_bus_slot_unref(slot);
        mounting_.insert(id);
        found->busy = true;
        changed_ = true;
    }
    sd_bus_message_unref(call);
}

int Drives::onMounted(sd_bus_message* reply, void* data, sd_bus_error*) {
    const Call& call = *static_cast<Call*>(data);
    Drives& self = *call.owner;
    self.mounting_.erase(call.id);
    self.changed_ = true;
    const auto found = std::ranges::find(self.volumes_, call.id, &Volume::id);
    const std::string name = found == self.volumes_.end() ? "Drive" : found->name;
    const std::string drive = found == self.volumes_.end() ? "" : found->drive;
    if (found != self.volumes_.end()) found->busy = false;
    const char* path = nullptr;
    if (const sd_bus_error* error = sd_bus_message_get_error(reply)) {
        std::fprintf(stderr, "drives: could not mount %s: %s\n", name.c_str(), error->message ? error->message : error->name);
        self.events_.push_back({Event::Kind::Failed, drive, name, "It could not be mounted", call.id});
    } else if (sd_bus_message_read_basic(reply, 's', &path) > 0) {
        if (found != self.volumes_.end()) found->mount = path;
        if (!call.quiet) self.events_.push_back({Event::Kind::Open, drive, name, path, call.id});
    }
    self.soon(0ms);
    return 0;
}

void Drives::eject(const std::string& id) {
    const auto drive = drives_.find(id);
    if (!bus_ || drive == drives_.end() || jobs_.contains(id)) return;
    Job job;
    job.drive = id;
    job.name = nameOf(id);
    // Unmount every volume, close the encrypted ones, then let the drive go. The next step is the last.
    if (drive->second.canPowerOff) job.steps.push_back({id, driveInterface, "PowerOff"});
    else if (drive->second.ejectable) job.steps.push_back({id, driveInterface, "Eject"});
    for (Volume& volume : volumes_) {
        if (volume.drive != id) continue;
        volume.busy = true;
        for (const auto& [base, opened] : opened_)
            if (opened == volume.id) job.steps.push_back({base, encryptedInterface, "Lock"});
    }
    for (const Volume& volume : volumes_)
        if (volume.drive == id && !volume.mount.empty()) job.steps.push_back({volume.id, filesystemInterface, "Unmount"});
    jobs_[id] = std::move(job);
    changed_ = true;
    next(id);
}

void Drives::next(const std::string& id) {
    const auto found = jobs_.find(id);
    if (found == jobs_.end()) return;
    Job& job = found->second;
    if (job.steps.empty()) {
        std::fprintf(stderr, "drives: %s can be unplugged\n", job.name.c_str());
        events_.push_back({Event::Kind::Ejected, id, job.name, {}, {}});
        jobs_.erase(found);
        soon(0ms);
        changed_ = true;
        return;
    }
    const Step step = std::move(job.steps.back());
    job.steps.pop_back();
    job.doing = step.method;
    sd_bus_message* call = nullptr;
    if (sd_bus_message_new_method_call(bus_, &call, service, step.path.c_str(), step.interface.c_str(), step.method.c_str()) < 0) return;
    sd_bus_message_append(call, "a{sv}", 0);
    sd_bus_message_set_allow_interactive_authorization(call, 1);
    auto* pending = new Call{this, id, false};
    sd_bus_slot* slot = nullptr;
    if (sd_bus_call_async(bus_, &slot, call, onStep, pending, patience) < 0) {
        delete pending;
        jobs_.erase(id);
    } else {
        sd_bus_slot_set_destroy_callback(slot, [](void* gone) { delete static_cast<Call*>(gone); });
        sd_bus_slot_set_floating(slot, 1);
        sd_bus_slot_unref(slot);
    }
    sd_bus_message_unref(call);
}

int Drives::onStep(sd_bus_message* reply, void* data, sd_bus_error*) {
    const std::string id = static_cast<Call*>(data)->id;
    Drives& self = *static_cast<Call*>(data)->owner;
    const auto found = self.jobs_.find(id);
    if (found == self.jobs_.end()) return 0;
    if (const sd_bus_error* error = sd_bus_message_get_error(reply)) {
        const std::string_view name = error->name ? error->name : "";
        std::fprintf(stderr, "drives: %s of %s failed: %s\n", found->second.doing.c_str(), found->second.name.c_str(),
                     error->message ? error->message : "");
        // Somebody else unmounted it meanwhile: that is what was wanted.
        if (!name.ends_with(".NotMounted")) {
            const bool busy = name.ends_with(".DeviceBusy");
            self.events_.push_back({Event::Kind::Failed, id, found->second.name,
                                    busy ? "A program is still using it" : "It could not be ejected", {}});
            self.jobs_.erase(found);
            self.changed_ = true;
            self.soon(0ms);
            return 0;
        }
    }
    self.next(id);
    return 0;
}
