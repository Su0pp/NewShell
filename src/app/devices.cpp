// What is plugged in, connected or running low, and brightness.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <utility>

#include "../settings.hpp"

void App::watchDevices() {
    loop_.before([this] {
        if (links_ && links_->process() && panel_) panel_->requestRedraw();
        checkDrives();
        checkPhone();
        if (bluetooth_ && bluetooth_->process()) {
            redrawSoon();
            checkBluetooth();
        }
        if (wifi_ && wifi_->process()) redrawSoon();
        audio_->update();
        flushBacklight();
    });
    loop_.service(links_);
    loop_.service(drives_);
    loop_.service(phone_);
    loop_.service(bluetooth_);
    loop_.service(wifi_);
    loop_.service<Audio>(audio_, [this](Audio& audio) {
        if (audio.collect()) redrawSoon();
        checkVolume();
    });
    loop_.part<UsbWatch>(usb_, [this](UsbWatch&) { checkUsb(); });
    loop_.service<Ddc>(ddc_, [this](Ddc& ddc) {
        ddc.acknowledge();
        if (panel_) panel_->requestRedraw();
    });
    loop_.service<Cameras>(cameras_, [](Cameras& cameras) { cameras.collect(); });
    loop_.service(power_);
    loop_.part(sysmon_);
    loop_.wait([this] { return brightnessWait(); });
    loop_.wait([this] { return Settings::get().osdLockKeys() ? leds_.timeout() : -1; });
    loop_.after([this] {
        checkInUse();
        checkPower();
        checkDevices();
        checkSystem();
        checkLocks();
    });
}

PowerState App::powerView() {
    PowerState view = power_ ? power_->state() : PowerState{};
    if (bluetooth_) {
        const BluetoothState bt = bluetooth_->state();
        for (const BluetoothState::Device& device : bt.devices) {
            if (!device.connected || device.battery < 0) continue;
            // The path ends in the address: /org/bluez/hci0/dev_AA_BB_CC_DD_EE_FF
            std::string address = device.path.substr(device.path.rfind('/') + 1);
            if (address.rfind("dev_", 0) == 0) address = address.substr(4);
            for (char& c : address) c = c == '_' ? ':' : static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            Peripheral item{address, device.name, device.icon, device.battery, false};
            const auto same = std::ranges::find_if(view.devices, [&](const Peripheral& other) { return other.key == address; });
            if (same != view.devices.end()) {
                same->name = item.name;
                same->icon = item.icon;
                same->percent = item.percent;
            } else {
                view.devices.push_back(std::move(item));
            }
        }
    }
    // A phone alone does not make a battery button for a computer that has none.
    if (phone_ && (view.available || !view.devices.empty())) {
        for (const PhoneDevice& device : phone_->state().devices) {
            if (!device.connected() || device.battery < 0) continue;
            const bool known = std::ranges::any_of(view.devices, [&](const Peripheral& other) { return other.name == device.name; });
            if (!known) view.devices.push_back({"phone:" + device.id, device.name, "phone", device.battery, device.charging});
        }
    }
    std::ranges::sort(view.devices, [](const Peripheral& a, const Peripheral& b) { return a.name < b.name; });
    return view;
}

// A device's battery running low gets a card, once at 20 % and once at 10 %, as the machine's does.
void App::checkDevices() {
    const PowerState view = powerView();
    std::map<std::string, int> seen;
    for (const Peripheral& device : view.devices) {
        const int level = device.charging || device.percent > 25 ? 100 : device.percent <= 10 ? 10 : device.percent <= 20 ? 20 : 100;
        const auto before = deviceWarned_.find(device.key);
        // A device met for the first time at a low level is warned about too (it just connected).
        const int warned = before == deviceWarned_.end() ? 100 : before->second;
        seen[device.key] = (device.percent > 25 || device.charging) ? 100 : std::min(warned, level);
        if (level >= warned || level == 100) continue;
        OsdEvent event{};
        event.kind = OsdEvent::Kind::Card;
        event.glyph = device.icon.empty() ? "\U000F008E" : osdBluetoothGlyph(device.icon);
        event.title = device.name + (level == 10 ? " battery very low" : " battery low");
        event.subtitle = std::format("{}% left", device.percent);
        event.on = false;
        showOsd(event);
    }
    deviceWarned_ = std::move(seen);
}

// The control centre's system card samples only while the panel is open.
void App::checkSystem() {
    if (!(panel_ && panel_->isOpen())) {
        sysmon_.watch(false);
        return;
    }
    if (sysmon_.update()) panel_->requestRedraw();
}

// Reads the battery when it is time; a bar follows, and a warning shows when it runs low.
void App::checkPower() {
    if (!power_ || !power_->update()) return;
    redrawAll();
    const PowerState& state = power_->state();
    if (!state.available || state.status != PowerState::Status::Discharging) {
        lowWarned_ = 100;  // plugged in again: the next drop warns again
        return;
    }
    // Once at 20 % and once at 10 %.
    const int level = state.percent <= 10 ? 10 : state.percent <= 20 ? 20 : 100;
    if (level >= lowWarned_) return;
    lowWarned_ = level;
    if (level == 100) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = "\U000F008E";
    event.title = level == 10 ? "Battery very low" : "Battery low";
    event.subtitle = std::format("{}% left", state.percent) +
                     (state.minutes >= 0 ? ", about " + durationText(state.minutes) : "");
    event.on = false;
    showOsd(event);
}

void App::checkVolume() {
    const AudioDevice* output = audio_ ? audio_->state().output() : nullptr;
    if (!output) {
        volumeSeen_.known = false;
        return;
    }
    const int percent = percentOf(output->level);
    const bool same = volumeSeen_.known && volumeSeen_.device == output->name;
    const bool changed = same && (percent != volumeSeen_.percent || output->muted != volumeSeen_.muted);
    volumeSeen_ = {true, output->name, percent, output->muted};
    if (!changed || !Settings::get().osdVolume()) return;
    // The control centre and the bar's audio popup show the volume themselves.
    if (panel_ && panel_->isOpen()) return;
    for (const auto& bar : outputs_) {
        if (bar->bar && bar->bar->audioOpen()) return;
    }
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Volume;
    event.level = output->level;
    event.muted = output->muted;
    showOsd(event);
}

void App::checkBluetooth() {
    if (!bluetooth_) return;
    const BluetoothState state = bluetooth_->state();
    if (!state.available) {
        connected_.clear();
        bluetoothKnown_ = false;
        return;
    }
    std::map<std::string, DeviceSeen> now;
    for (const auto& device : state.devices) {
        if (device.connected) now[device.path] = {device.name, device.icon};
    }
    if (bluetoothKnown_ && Settings::get().osdDevices()) {
        for (const auto& [path, device] : now) {
            if (connected_.contains(path)) continue;
            OsdEvent event{};
            event.glyph = osdBluetoothGlyph(device.icon);
            event.title = device.name;
            event.subtitle = "Connected";
            showOsd(event);
        }
        for (const auto& [path, device] : connected_) {
            if (now.contains(path)) continue;
            OsdEvent event{};
            event.glyph = osdBluetoothGlyph(device.icon);
            event.title = device.name;
            event.subtitle = "Disconnected";
            showOsd(event);
        }
    }
    connected_ = std::move(now);
    bluetoothKnown_ = true;
}

void App::checkUsb() {
    for (const UsbWatch::Event& event : usb_.read()) {
        if (!Settings::get().osdDevices()) continue;
        OsdEvent shown{};
        shown.glyph = theme::glyphUsb;
        shown.title = event.name;
        shown.subtitle = std::string(event.added ? "Connected" : "Disconnected");
        showOsd(shown);
    }
}

void App::checkLocks() {
    if (!Settings::get().osdLockKeys()) return;
    for (const auto& [key, on] : leds_.poll()) {
        OsdEvent event{};
        if (key == "caps") {
            event.glyph = theme::glyphCaps;
            event.title = "Caps Lock";
        } else if (key == "num") {
            event.glyph = theme::glyphNum;
            event.title = "Num Lock";
        } else {
            event.glyph = theme::glyphScroll;
            event.title = "Scroll Lock";
        }
        event.subtitle = on ? "On" : "Off";
        event.on = on;
        showOsd(event);
    }
}

namespace {

std::string smallLetters(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

// What people call a program: the Name of the entry that starts it, else what it calls itself.
std::string knownName(const std::vector<DesktopApp>& apps, const std::string& binary, const std::string& application, const std::string& id) {
    std::string program = smallLetters(binary);
    if (program.starts_with(".")) program.erase(0, 1);
    for (const char* ending : {"-wrapped", ".bin", "-bin"})
        if (program.ends_with(ending)) program.resize(program.size() - std::strlen(ending));
    for (const DesktopApp& app : apps) {
        const std::string entry = smallLetters(app.id);
        if (!id.empty() && entry == smallLetters(id)) return app.name;
        if (program.empty()) continue;
        std::string command = app.exec.substr(0, app.exec.find(' '));
        command = smallLetters(command.substr(command.rfind('/') + 1));
        if (entry == program || entry.ends_with("." + program) || command == program) return app.name;
    }
    // What the sound and video libraries inside a program say says nothing.
    const std::string said = smallLetters(application);
    const bool vague = said.empty() || said.starts_with("webrtc") || said.starts_with("chromium") || said.starts_with("pipewire") || said.starts_with("alsa") || said.starts_with("recordstream");
    if (!vague) return application;
    if (program.empty() || program == "pipewire" || program == "wireplumber" || program == "electron") return "An app";
    program[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(program[0])));
    return program;
}

}  // namespace

void App::checkInUse() {
    const bool wanted = Settings::get().privacyPill() && audio_ && cameras_;
    const std::vector<AudioListener> listeners = wanted ? audio_->state().listeners : std::vector<AudioListener>{};
    const std::vector<Cameras::User> users = wanted ? cameras_->users() : std::vector<Cameras::User>{};
    if (listeners == listenersSeen_ && users == camerasSeen_) return;
    listenersSeen_ = listeners;
    camerasSeen_ = users;
    const std::vector<DesktopApp> apps = listeners.empty() && users.empty() ? std::vector<DesktopApp>{} : scanApplications();
    const auto describe = [&](const std::vector<std::string>& names, bool muted) {
        BarState::InUse use;
        use.shown = !names.empty();
        use.muted = muted;
        std::vector<std::string> once;
        for (const std::string& name : names)
            if (std::ranges::find(once, name) == once.end()) once.push_back(name);
        for (std::size_t i = 0; i < once.size() && i < 3; ++i) use.names += (i ? ", " : "") + once[i];
        if (once.size() > 3) use.names += " and " + std::to_string(once.size() - 3) + " more";
        return use;
    };
    std::vector<std::string> names;
    bool muted = !listeners.empty();
    for (const AudioListener& listener : listeners) {
        names.push_back(knownName(apps, listener.binary, listener.application, listener.id));
        muted = muted && listener.muted;
    }
    microphone_ = describe(names, muted);
    names.clear();
    for (const Cameras::User& user : users) names.push_back(knownName(apps, user.program, "", ""));
    camera_ = describe(names, false);
    redrawAll();
}

std::optional<float> App::brightness(const std::string& output) const {
    const std::vector<Ddc::Monitor> monitors = ddc_ ? ddc_->monitors() : std::vector<Ddc::Monitor>{};
    const bool laptop = output.starts_with("eDP") || output.starts_with("LVDS");
    if (backlight_.available && (laptop || monitors.empty())) return backlight_.value;
    for (const Ddc::Monitor& monitor : monitors)
        if (monitor.connector == output) return monitor.level;
    if (!Settings::get().brightnessTogether()) return std::nullopt;
    if (backlight_.available) return backlight_.value;
    if (!monitors.empty()) return monitors.front().level;
    return std::nullopt;
}

void App::setBrightness(const std::string& output, float level) {
    level = std::clamp(level, 0.0f, 1.0f);
    const bool together = Settings::get().brightnessTogether();
    const bool laptop = output.starts_with("eDP") || output.starts_with("LVDS");
    if (backlight_.available && (together || laptop || !ddc_ || ddc_->monitors().empty())) {
        backlight_.value = level;
        backlightPending_ = true;
        flushBacklight();
    }
    if (ddc_) ddc_->set(together ? std::string{} : output, level);
}

void App::lookAtBrightness() {
    if (!backlightPending_) backlight_ = sys::readBacklight();
    if (ddc_) ddc_->look();
}

int App::brightnessWait() const {
    if (!backlightPending_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(backlightWritten_ + std::chrono::milliseconds(60) - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

// The backlight is set by a program, so while dragging it is run at most every so often and once more
// at the end.
void App::flushBacklight() {
    if (!backlightPending_ || brightnessWait() > 0) return;
    backlightPending_ = false;
    backlightWritten_ = std::chrono::steady_clock::now();
    const int percent = static_cast<int>(std::lround(std::max(backlight_.value, 0.01f) * 100));
    if (percent == backlightSent_) return;
    backlightSent_ = percent;
    sys::setBacklight(backlight_.value);
}

void App::stepBrightness(int direction) {
    const std::string focused = wm_ ? wm_->focusedMonitor() : std::string{};
    const std::optional<float> before = brightness(focused);
    if (!before) {
        showOsd({OsdEvent::Kind::Card, "\U000F00DF", "Brightness cannot be set", "See the log for why", 0, false, false});
        return;
    }
    // To a round number, so that the steps up and down meet.
    const float level = std::clamp(std::round(*before * 20 + static_cast<float>(direction)) / 20, 0.0f, 1.0f);
    setBrightness(focused, level);
    if (panel_ && panel_->isOpen()) {
        panel_->requestRedraw();
        return;
    }
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Volume;
    event.glyph = "\U000F00DF";
    event.level = level;
    showOsd(event);
}

void App::checkPhone() {
    if (Settings::get().phone() != (phone_ != nullptr) && !phoneTried_) {
        phoneTried_ = Settings::get().phone();  // without a session bus there is no point in trying again
        phone_ = phoneTried_ ? Phone::connect() : nullptr;
        redrawAll();
        if (panel_) panel_->requestRedraw();
    }
    if (!Settings::get().phone()) phoneTried_ = false;
    if (!phone_) return;
    if (phone_->process()) {
        redrawAll();  // its battery
        if (panel_) panel_->requestRedraw();
    }
    for (const Phone::Event& event : phone_->take()) {
        if (!event.folder.empty()) openFolder(event.folder);
        else showOsd({OsdEvent::Kind::Card, theme::glyphPhone, event.title, event.detail, 0, false, !event.bad});
    }
}

void App::checkDrives() {
    if (!drives_) return;
    // The buttons on a drive's notification.
    if (notifications_)
        for (const auto& [id, key] : notifications_->takeInvoked()) {
            const auto found = noteDrives_.find(id);
            if (found == noteDrives_.end()) continue;
            const auto [drive, volume] = found->second;
            if (key == "eject") drives_->eject(drive);
            else drives_->open(volume);
        }
    if (drives_->process() && panel_) panel_->requestRedraw();
    for (const Drives::Event& event : drives_->take()) {
        const auto withdraw = [&] {
            const auto note = driveNotes_.find(event.drive);
            if (note == driveNotes_.end()) return;
            if (notifications_) notifications_->withdraw(note->second);
            noteDrives_.erase(note->second);
            driveNotes_.erase(note);
            notificationsChanged();
        };
        switch (event.kind) {
            case Drives::Event::Kind::Arrived: {
                if (Settings::get().driveMount())
                    for (const Drives::Volume& volume : drives_->volumes())
                        if (volume.drive == event.drive && !volume.locked) drives_->open(volume.id, true);
                if (!notifications_) break;
                Notification note;
                note.app = "Drives";
                note.summary = event.name;
                note.body = event.detail;
                note.icon = notifications_->iconNamed("drive-removable-media-usb");
                note.actions = {{"default", "Open"}, {"open", "Open"}, {"eject", "Eject"}};
                const std::uint32_t id = notifications_->post(std::move(note), 8000);
                driveNotes_[event.drive] = id;
                noteDrives_[id] = {event.drive, event.volume};
                notificationsChanged();
                break;
            }
            case Drives::Event::Kind::Left: withdraw(); break;
            case Drives::Event::Kind::Open:
                openFolder(event.detail);
                if (panel_) panel_->close();
                break;
            case Drives::Event::Kind::Ejected:
                withdraw();
                showOsd({OsdEvent::Kind::Card, "\U000F01EA", event.name, "Safe to unplug", 0, false, true});
                break;
            case Drives::Event::Kind::Failed:
                showOsd({OsdEvent::Kind::Card, "\U000F01EA", event.name, event.detail, 0, false, false});
                break;
        }
    }
}
