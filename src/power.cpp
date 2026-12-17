#include "power.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <format>
#include <cctype>
#include <initializer_list>

namespace fs = std::filesystem;

namespace {

constexpr auto interval = std::chrono::seconds(10);

bool number(const fs::path& path, double& value) {
    std::ifstream file(path);
    return static_cast<bool>(file >> value);
}

std::string word(const fs::path& path) {
    std::ifstream file(path);
    std::string text;
    file >> text;
    return text;
}

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// "hid-aa:bb:cc:dd:ee:ff-battery" and the like: the Bluetooth address in a name, or empty.
std::string addressIn(const std::string& name) {
    const std::string text = lower(name);
    for (std::size_t i = 0; i + 17 <= text.size(); ++i) {
        bool ok = true;
        for (std::size_t k = 0; k < 17 && ok; ++k) {
            const char c = text[i + k];
            ok = k % 3 == 2 ? c == ':' : std::isxdigit(static_cast<unsigned char>(c)) != 0;
        }
        if (ok) return text.substr(i, 17);
    }
    return {};
}

Peripheral peripheralOf(const fs::path& folder, double capacity) {
    Peripheral device;
    const std::string folderName = folder.filename().string();
    std::string model;
    if (std::ifstream file(folder / "model_name"); file) std::getline(file, model);
    while (!model.empty() && std::isspace(static_cast<unsigned char>(model.back()))) model.pop_back();
    const std::string address = addressIn(folderName);
    if (!model.empty() && lower(model) != "unknown") {
        device.name = model;
    } else if (!address.empty() || folderName.rfind("hid-", 0) == 0) {
        device.name = "Wireless device";  // sysfs names it by address only
    } else {
        device.name = folderName;
        if (const auto dash = device.name.rfind("-battery"); dash != std::string::npos) device.name.erase(dash);
    }
    device.key = !address.empty() ? address : lower(device.name);
    device.percent = std::clamp(static_cast<int>(std::lround(capacity)), 0, 100);
    device.charging = word(folder / "status") == "Charging";
    const std::string hint = lower(device.name);
    const auto has = [&](std::initializer_list<const char*> words) {
        return std::ranges::any_of(words, [&](const char* w) { return hint.find(w) != std::string::npos; });
    };
    if (has({"mouse", "mx master", "mx anywhere", "g pro", "razer", "viper", "deathadder"})) device.icon = "input-mouse";
    else if (has({"keyboard", "keychron", "k380", "k860"})) device.icon = "input-keyboard";
    else if (has({"headset", "headphone", "buds", "airpods", "arctis", "wh-1000", "g733"})) device.icon = "audio-headset";
    else if (has({"controller", "gamepad", "dualsense", "dualshock", "xbox", "pro controller", "joy-con"})) device.icon = "input-gaming";
    return device;
}

// The machine's own batteries added up, and apart from them those of devices.
PowerState readSysfs() {
    PowerState state;
    std::error_code error;
    // NEWSHELL_POWER_SUPPLY stands in for the folder in tests.
    const char* folder = std::getenv("NEWSHELL_POWER_SUPPLY");
    double now = 0, full = 0, design = 0, watts = 0, percentSum = 0;
    int count = 0;
    bool charging = false, discharging = false, allFull = true, anyStatus = false, mains = false;
    for (const auto& entry : fs::directory_iterator(folder ? folder : "/sys/class/power_supply", error)) {
        const std::string kind = word(entry.path() / "type");
        if (kind == "Mains" || kind == "USB" || kind == "USB_PD" || kind == "USB_C") {
            double online = 0;
            if (number(entry.path() / "online", online) && online > 0) mains = true;
            continue;
        }
        if (kind != "Battery") continue;
        const std::string scope = word(entry.path() / "scope");
        double capacity = 0;
        if (!scope.empty() && scope != "System") {
            // A headset, mouse, keyboard or controller: listed on its own, not part of the machine's.
            if (number(entry.path() / "capacity", capacity)) state.devices.push_back(peripheralOf(entry.path(), capacity));
            continue;
        }
        if (!number(entry.path() / "capacity", capacity)) continue;
        ++count;
        percentSum += capacity;
        const std::string status = word(entry.path() / "status");
        if (!status.empty()) anyStatus = true;
        charging = charging || status == "Charging";
        discharging = discharging || status == "Discharging";
        allFull = allFull && status == "Full";

        // Energy in µWh, or charge in µAh turned into it with the voltage.
        double volts = 0;  // µV
        number(entry.path() / "voltage_now", volts);
        double designVolts = 0;
        number(entry.path() / "voltage_min_design", designVolts);
        const auto energy = [&](const char* energyFile, const char* chargeFile) {
            double value = 0;
            if (number(entry.path() / energyFile, value)) return value;
            if (number(entry.path() / chargeFile, value)) {
                const double v = designVolts > 0 ? designVolts : volts;
                return value * v / 1e6;
            }
            return 0.0;
        };
        now += energy("energy_now", "charge_now");
        full += energy("energy_full", "charge_full");
        design += energy("energy_full_design", "charge_full_design");
        double power = 0;
        if (number(entry.path() / "power_now", power)) {
            watts += power / 1e6;
        } else if (double current = 0; number(entry.path() / "current_now", current)) {
            watts += std::abs(current) * (volts > 0 ? volts : designVolts) / 1e12;
        }
    }
    std::ranges::sort(state.devices, [](const Peripheral& a, const Peripheral& b) { return a.name < b.name; });
    if (count == 0) return state;
    state.available = true;
    state.percent = std::clamp(static_cast<int>(std::lround(percentSum / count)), 0, 100);
    state.plugged = mains;
    state.watts = std::abs(watts);
    using Status = PowerState::Status;
    state.status = charging      ? Status::Charging
                   : discharging ? Status::Discharging
                   : anyStatus && allFull ? Status::Full
                   : anyStatus && mains   ? Status::NotCharging
                                          : Status::Unknown;
    if (state.status == Status::Unknown && mains) state.status = Status::NotCharging;
    if (design > 0 && full > 0) state.health = std::clamp(static_cast<int>(std::lround(100 * full / design)), 0, 100);
    if (state.watts > 0.5) {
        if (state.status == Status::Discharging) state.minutes = static_cast<int>(std::lround(60 * now / 1e6 / state.watts));
        if (state.status == Status::Charging && full > now)
            state.minutes = static_cast<int>(std::lround(60 * (full - now) / 1e6 / state.watts));
    }
    if (state.minutes > 99 * 60) state.minutes = -1;
    return state;
}

}  // namespace

std::string durationText(int minutes) {
    if (minutes < 0) return "";
    const int hours = minutes / 60, rest = minutes % 60;
    if (hours == 0) return std::format("{} min", rest);
    if (rest == 0) return std::format("{} h", hours);
    return std::format("{} h {} min", hours, rest);
}

Power::Power() { update(true); }

Power::~Power() {
    if (bus_) sd_bus_flush_close_unref(bus_);
}

int Power::timeout() const {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(next_ - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

sd_bus* Power::bus() {
    if (busTried_) return bus_;
    busTried_ = true;
    if (sd_bus_open_system(&bus_) < 0) {
        bus_ = nullptr;
        return nullptr;
    }
    sd_bus_set_method_call_timeout(bus_, 400'000);  // µs: a stuck daemon must not stall the shell
    return bus_;
}

bool Power::update(bool force) {
    const auto now = std::chrono::steady_clock::now();
    if (!force && now < next_) return false;
    // A desktop has nothing to watch, so it looks again only now and then.
    next_ = now + (state_.available || first_ ? interval : std::chrono::seconds(60));
    PowerState fresh = readSysfs();
    // Only a machine with a battery cares about profiles in the bar; a desktop skips the bus.
    PowerState before = state_;
    state_ = std::move(fresh);
    readProfiles();
    const bool changed = first_ || state_.available != before.available || state_.percent != before.percent ||
                         state_.status != before.status || state_.plugged != before.plugged ||
                         std::abs(state_.watts - before.watts) > 0.05 || state_.minutes != before.minutes ||
                         state_.profile != before.profile || state_.profiles != before.profiles ||
                         state_.devices != before.devices;
    first_ = false;
    return changed;
}

void Power::readProfiles() {
    state_.hasProfiles = false;
    state_.profile.clear();
    state_.profiles.clear();
    if (!state_.available) return;  // the popup only exists with a battery
    sd_bus* connection = bus();
    if (!connection) return;
    static constexpr struct { const char* name; const char* path; } names[] = {
        {"org.freedesktop.UPower.PowerProfiles", "/org/freedesktop/UPower/PowerProfiles"},
        {"net.hadess.PowerProfiles", "/net/hadess/PowerProfiles"},
    };
    for (const auto& candidate : names) {
        if (!destination_.empty() && destination_ != candidate.name) continue;
        sd_bus_error error = SD_BUS_ERROR_NULL;
        char* active = nullptr;
        if (sd_bus_get_property_string(connection, candidate.name, candidate.path, candidate.name,
                                       "ActiveProfile", &error, &active) < 0) {
            sd_bus_error_free(&error);
            continue;
        }
        state_.profile = active ? active : "";
        free(active);
        destination_ = candidate.name;
        path_ = candidate.path;

        sd_bus_message* reply = nullptr;
        if (sd_bus_get_property(connection, candidate.name, candidate.path, candidate.name, "Profiles",
                                &error, &reply, "aa{sv}") >= 0 &&
            sd_bus_message_enter_container(reply, 'a', "a{sv}") >= 0) {
            while (sd_bus_message_enter_container(reply, 'a', "{sv}") > 0) {
                std::string profile;
                while (sd_bus_message_enter_container(reply, 'e', "sv") > 0) {
                    const char* key = nullptr;
                    sd_bus_message_read_basic(reply, 's', &key);
                    if (key && std::string_view(key) == "Profile" &&
                        sd_bus_message_enter_container(reply, 'v', "s") >= 0) {
                        const char* value = nullptr;
                        if (sd_bus_message_read_basic(reply, 's', &value) > 0 && value) profile = value;
                        sd_bus_message_exit_container(reply);
                    } else {
                        sd_bus_message_skip(reply, "v");
                    }
                    sd_bus_message_exit_container(reply);
                }
                sd_bus_message_exit_container(reply);
                if (!profile.empty()) state_.profiles.push_back(profile);
            }
        }
        sd_bus_message_unref(reply);
        sd_bus_error_free(&error);
        state_.hasProfiles = !state_.profiles.empty();
        return;
    }
    destination_.clear();
}

bool Power::setProfile(const std::string& profile) {
    sd_bus* connection = bus();
    if (!connection || destination_.empty()) return false;
    sd_bus_error error = SD_BUS_ERROR_NULL;
    const int result = sd_bus_set_property(connection, destination_.c_str(), path_.c_str(),
                                           destination_.c_str(), "ActiveProfile", &error, "s",
                                           profile.c_str());
    sd_bus_error_free(&error);
    update(true);
    return result >= 0;
}
