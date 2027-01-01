// The control centre's panel and its main page.
#include "hub.hpp"

using namespace drawing;

namespace {

constexpr float hubBanner = 68;
constexpr float hubRow = 60;
constexpr float hubTile = 68;
constexpr float driveRow = 52;
constexpr float levelRowHeight = 48;  // a slider in the card of both
constexpr float hubShift = 40;  // how far a page slides while it changes

constexpr const char* glyphImage = "\U000F02E9";
constexpr const char* glyphPower = "\U000F0425";
constexpr const char* glyphLogout = "\U000F0343";
constexpr const char* glyphRestart = "\U000F0709";

constexpr const char* glyphDrive = "\U000F129E";
constexpr const char* glyphEject = "\U000F01EA";

constexpr const char* glyphBrightness = "\U000F00DF";

constexpr const char* glyphNight = "\U000F0594";

}  // namespace

namespace drawing {

const char* wifiGlyph(int strength, bool locked) {
    if (strength >= 75) return locked ? "\U000F0929" : "\U000F0928";
    if (strength >= 50) return locked ? "\U000F0926" : "\U000F0925";
    if (strength >= 25) return locked ? "\U000F0923" : "\U000F0922";
    return locked ? "\U000F0920" : "\U000F091F";
}

const char* phoneGlyph(const std::string& kind) {
    if (kind == "tablet") return "\U000F04F6";
    if (kind == "desktop" || kind == "laptop") return "\U000F0322";
    if (kind == "tv") return "\U000F0502";
    return theme::glyphPhone;
}

std::string phoneStatus(const PhoneDevice& device) {
    using Pairing = PhoneDevice::Pairing;
    if (device.pairing == Pairing::Asks) return "Wants to pair" + (device.key.empty() ? "" : " \u00b7 " + device.key);
    if (device.pairing == Pairing::Asked) return "Accept on the device" + (device.key.empty() ? "" : " \u00b7 " + device.key);
    if (device.pairing == Pairing::None) return "Not paired";
    if (!device.reachable) return "Not connected";
    std::string status = device.battery >= 0 ? std::format("{}%{}", device.battery, device.charging ? ", charging" : "") : "Connected";
    if (!device.network.empty()) status += " \u00b7 " + device.network;
    return status;
}

void HubBuilder::build() {
    if (hub.slide <= 0.001f) return;
    const Rect panel = at(0, 0, hubPanelWidth, height);
    shape(panel, theme::shapeXl, theme::surfaceContainer);
    b.scene.pills.push_back(panel);
    b.scene.popupPanels.push_back(panel);
    b.scene.hits.push_back({panel, {ControlKind::Panel}});

    const float other = clamp01(hub.page);
    if (other < 0.99f) page(mainPage(), 1 - other, -hubShift * other);
    if (other > 0.01f) page(hub.phonePage ? phonePage() : hub.wifiPage ? wifiPage() : bluetoothPage(), other, hubShift * (1 - other));
    if (hub.power > 0.01f) powerMenu();
}

void HubBuilder::page(Box content, float shown, float dx) {
    alpha = shown;
    shift = dx;
    const Rect room = at(hubMargin, hubMargin, hubInner, height - 2 * hubMargin, dx);
    content.fit(room.height);
    content.place(room);
}

// ---- What the pages are made of ----

Box HubBuilder::words(std::string content, const TextStyle& style, float strength, bool left) {
    return Box([this, content = std::move(content), style, strength, left](const Rect& r) { label(r, content, style, alpha * strength, left); });
}

Box HubBuilder::glyph(const char* icon, float size, theme::Color color, float strength) {
    return words(icon, iconSized(color, size), strength, false);
}

Box HubBuilder::filled(Box box, float radius, theme::Color color) {
    box.drawn([this, radius, color](const Rect& r) { shape(r, radius, faded(color, alpha)); });
    return box;
}

Box HubBuilder::pressed(Box box, const Control& control, float resting, theme::Color color, theme::Color ink, bool enabled) {
    const float radius = b.pressedRadius(control, resting, theme::shapeSm);
    box.drawn([this, control, radius, color, ink, enabled](const Rect& r) {
        if (enabled) button(control, r, radius, color, ink, alpha);
        else shape(r, radius, faded(color, alpha));
    });
    return box;
}

Box HubBuilder::roundButton(const Control& control, float size, const char* icon, float iconSize, theme::Color color, theme::Color ink, bool enabled,
                            std::optional<float> resting) {
    return pressed(stack(glyph(icon, iconSize, ink, enabled ? 1 : 0.38f)), control, resting.value_or(size / 2), color, ink, enabled).wide(size).tall(size);
}

Box HubBuilder::chip(const Control& control, const std::string& content, float width, float height, theme::Color color, theme::Color ink, int weight) {
    return pressed(stack(words(content, text(weight, ink, theme::textSm), 1, false)), control, height / 2, color, ink).wide(width).tall(height);
}

Box HubBuilder::entry(Box icon, float iconGap, Box name, Box detail, float top, float between, std::optional<Box> right, float rightGap) {
    Box lines = column(std::move(name).tall(20), std::move(detail)).spaced(between).padded(top, 0, 0, 0).grow();
    if (right) lines = row(std::move(lines), std::move(*right)).spaced(rightGap).grow();
    return row(std::move(icon), std::move(lines)).spaced(iconGap);
}

Box HubBuilder::pageHead(const std::string& title, const std::string& subtitle, std::vector<Box> buttons) {
    Box lines = column(words(title, text(theme::weightBold, theme::onSurface, 18)).tall(22),
                       words(subtitle, text(theme::weightText, theme::onSurfaceVariant, theme::textSm)).tall(16))
                    .spaced(1).padded(3, 0, 0, 0).grow();
    return row(roundButton({ControlKind::Back}, 44, theme::glyphChevronLeft, 22, theme::surfaceContainerHigh, theme::onSurface),
               row(std::move(lines), std::move(buttons)).spaced(8).grow())
        .spaced(12).tall(44);
}

Box HubBuilder::nothing(const char* icon, const std::string& line, const std::string& detail) {
    return column(space(), glyph(icon, 40, theme::outline).tall(44),
                  words(line, text(theme::weightText, theme::onSurfaceVariant), 1, false).tall(20),
                  when(!detail.empty(), [&] { return words(detail, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), 1, false).tall(18); }),
                  Box().grow().tall(12))
        .spaced(4).grow();
}

// ---- The main page ----

// On a low screen it leaves out, in this order: the system card, the player switcher, all drives but the first, the phone,
// that drive, the song's progress and the last two tiles.
Box HubBuilder::mainPage() {
    return column(banner(), levels(), tiles(),
                  when(hub.phone.installed, [&] { return phoneCard().leaves(4); }),
                  when(hub.system, [&] { return systemCard().leaves(1); }),
                  when(!hub.drives.empty(), [&] { return drivesCard().leaves(5); }),
                  when(hub.media.available, [&] { return playerCard(); }),
                  // At least their heading, and all the room there is.
                  Box([this](const Rect& r) { notifications(r.y - originY + 6, alpha, shift); }).tall(6 + 32).grow())
        .spaced(hubGap);
}

// The banner: who is logged in, how long for, and the buttons. It is the coloured card of the panel.
Box HubBuilder::banner() {
    const theme::Color ink = theme::onPrimaryContainer, quiet = theme::mix(theme::primaryContainer, ink, 0.12f);
    const auto act = [&](ControlKind kind, const char* icon) { return roundButton({kind}, 40, icon, 18, quiet, ink); };
    const float open = clamp01(hub.power);
    Box who = column(words(hub.user, text(theme::weightBold, ink, theme::textLg)).tall(22), words(hub.uptime, text(theme::weightText, ink)).tall(18))
                  .padded(14, 0, 0, 0).grow();
    Box power = roundButton({ControlKind::HubPower}, 40, glyphPower, 18, theme::mix(quiet, theme::errorContainer, open),
                            open > 0.5f ? theme::onErrorContainer : ink, true, lerp(20, theme::shapeMd, open));
    return filled(row(filled(stack(glyph(glyphAccount, 24, theme::onPrimary)), 21, theme::primary).wide(42).tall(42),
                      row(std::move(who), act(ControlKind::HubSettings, "\U000F0493"), act(ControlKind::HubWallpaper, glyphImage),
                          act(ControlKind::HubLock, glyphLock), std::move(power))
                          .spaced(8).grow())
                      .spaced(12).padded(0, 14).tall(hubBanner),
                  cardRadius, theme::primaryContainer);
}

// The card with the volume and, where a screen can be dimmed, the brightness.
Box HubBuilder::levels() {
    return filled(column(levelRow(true), when(hub.backlight, [&] { return levelRow(false); })).padded(4, 10), cardRadius, theme::surfaceContainerHigh);
}

// The volume (with a mute button) or the brightness.
Box HubBuilder::levelRow(bool volume) {
    const AudioDevice* output = hub.audio ? hub.audio->output() : nullptr;
    const bool there = !volume || output;
    const bool muted = volume && output && output->muted;
    const float level = volume ? (output ? output->level : 0) : hub.brightness;
    Box icon = glyph(glyphBrightness, 22, theme::primary).wide(40).tall(40);
    if (volume)
        icon = roundButton({ControlKind::Mute, "out"}, 40, volumeGlyph(level, muted || !output), 20, muted ? theme::surfaceContainerHighest : theme::primaryContainer,
                           muted ? theme::onSurfaceVariant : theme::onPrimaryContainer, there, muted ? theme::shapeMd : 20);
    return row(std::move(icon),
               Box([=, this](const Rect& r) {
                   b.slider(r, level, muted, {ControlKind::Level, volume ? "out" : "bright"}, theme::primary, theme::surfaceContainerHighest, 16, alpha, there);
               }).tall(36).grow(),
               words(there ? percentage(level) : "--", text(theme::weightText, theme::onSurface), 1, false).wide(44))
        .spaced(10).tall(levelRowHeight);
}

Box HubBuilder::tiles() {
    const BluetoothState& bt = hub.bluetooth;
    std::string btStatus = !bt.available ? "No adapter" : !bt.powered ? "Off" : "On";
    if (bt.available && bt.powered) {
        const auto connected = std::ranges::count_if(bt.devices, &BluetoothState::Device::connected);
        if (connected == 1) btStatus = std::ranges::find_if(bt.devices, &BluetoothState::Device::connected)->name;
        if (connected > 1) btStatus = std::to_string(connected) + " connected";
    }
    const WifiState& wf = hub.wifi;
    const auto* active = wf.active();
    std::string wifiStatus = !wf.available ? "Unavailable" : !wf.enabled ? "Off" : "On";
    if (wf.available && wf.enabled) {
        if (wf.connecting()) wifiStatus = "Connecting\u2026";
        else if (active) wifiStatus = active->ssid;
    }
    // A cable counts when no Wi-Fi is in use, and a VPN is worth knowing about either way.
    const bool byCable = hub.links.wired() && !active;
    if (byCable) wifiStatus = "Wired";
    else if (!wf.available && !hub.links.links.empty()) wifiStatus = "Not connected";
    if (hub.links.vpn()) wifiStatus += " \u00b7 VPN";
    const char* wifiIcon = byCable                        ? glyphCable
                           : !wf.available || !wf.enabled ? glyphWifiOff
                           : active                       ? wifiGlyph(active->strength, false)
                                                          : glyphWifi;
    const auto pair = [](Box left, Box right) { return row(std::move(left).grow(), std::move(right).grow()).spaced(hubGap); };
    return column(pair(tile("wifi", wifiIcon, wf.available && !byCable ? "Wi-Fi" : "Network", wifiStatus, hub.tiles[0], wf.available || !hub.links.links.empty()),
                       tile("bluetooth", bt.available && bt.powered ? theme::glyphBluetooth : theme::glyphBluetoothOff, "Bluetooth", btStatus, hub.tiles[1],
                            bt.available)),
                  pair(tile("dnd", hub.dnd ? glyphBellOff : glyphBell, "Do not disturb", hub.dnd ? "On" : "Off", hub.tiles[2], true),
                       tile("night", glyphNight, "Night mode", hub.night ? "On" : "Off", hub.tiles[3], true)),
                  pair(tile("game", theme::glyphGamepad, "Game mode", hub.gameAuto ? "On (fullscreen)" : hub.game ? "On" : "Off", hub.tiles[4], true),
                       tile("caffeine", theme::glyphCoffee, "Caffeine", !hub.caffeineAvailable ? "Unavailable" : hub.caffeine ? "On" : "Off", hub.tiles[5],
                            hub.caffeineAvailable))
                      .leaves(7))
        .spaced(hubGap);
}

// A quick toggle: it fills and rounds more while on.
Box HubBuilder::tile(const char* id, const char* icon, const std::string& title, const std::string& status, float on, bool enabled) {
    const float t = clamp01(on);
    const theme::Color ink = theme::mix(theme::onSurface, theme::onPrimaryContainer, t);
    const float dim = enabled ? 1.0f : 0.5f;
    return pressed(entry(glyph(icon, 22, theme::mix(theme::onSurfaceVariant, theme::onPrimaryContainer, t), dim).wide(30), 8,
                         words(title, text(theme::weightBold, ink), dim), words(status, text(theme::weightText, ink, theme::textSm), 0.8f * dim).tall(18),
                         15, 0, {}, 0)
                       .padded(0, 10, 0, 14).tall(hubTile),
                   {ControlKind::Tile, id}, lerp(cardRadius, theme::shapeXl, t), theme::mix(theme::surfaceContainerHigh, theme::primaryContainer, t), ink, enabled);
}

// The phone on the main page: how it is doing, and what is wanted of it most.
Box HubBuilder::phoneCard() {
    const PhoneDevice* device = hub.phone.main();
    const auto asks = std::ranges::find(hub.phone.devices, PhoneDevice::Pairing::Asks, &PhoneDevice::pairing);
    if (asks != hub.phone.devices.end()) device = &*asks;
    const bool here = device && device->connected();
    std::vector<Box> actions;
    const auto act = [&](const char* verb, const char* icon, bool can) {
        if (can)
            actions.push_back(roundButton({ControlKind::PhoneAction, std::string(verb) + ":" + device->id}, 38, icon, 18, theme::surfaceContainerHighest, theme::onSurface));
    };
    act("ring", "\U000F009E", here && device->rings);
    act("files", "\U000F0552", here && device->takesFiles);
    act("clipboard", "\U000F014C", here && device->takesClipboard);
    return pressed(entry(glyph(device ? phoneGlyph(device->kind) : theme::glyphPhone, 22, here ? theme::primary : theme::onSurfaceVariant).wide(30), 8,
                         words(device ? device->name : "Phone", text(theme::weightBold, theme::onSurface)),
                         words(device ? phoneStatus(*device) : "Pair one with KDE Connect", text(theme::weightText, theme::onSurfaceVariant, theme::textSm)).tall(18),
                         11, 0, when(!actions.empty(), [&] { return row(std::move(actions)).spaced(6); }), 10)
                       .padded(0, 11, 0, 14).tall(hubRow),
                   {ControlKind::PhoneCard}, cardRadius, theme::surfaceContainerHigh, theme::onSurface);
}

// Processor, memory and graphics card: a figure, a line of detail and a graph of the last
// seconds each. A card the machine has no figure for (no graphics card we can read) is left out.
Box HubBuilder::systemCard() {
    const SystemStats& stats = *hub.system;
    const auto temp = [](int celsius) { return celsius >= 0 ? std::format("{}\u00b0C", celsius) : std::string(); };
    const auto part = [&](const char* name, bool known, float value, const std::string& detail, const std::deque<float>& history, theme::Color accent) {
        // The last samples as thin columns, newest at the right.
        Box graph([this, &history, accent](const Rect& r) {
            const std::size_t slots = SystemStats::history, have = history.size();
            const float step = r.width / static_cast<float>(slots);
            shape({r.x, r.y + r.height - 1, r.width, 1}, 0.5f, faded(theme::outlineVariant, alpha));
            for (std::size_t k = 0; k < have; ++k) {
                const float share = std::clamp(history[k], 0.0f, 1.0f), bar = std::max(2.0f, share * r.height);
                shape({r.x + static_cast<float>(slots - have + k) * step, r.y + r.height - bar, std::max(1.0f, step - 1), bar}, 1,
                      faded(accent, alpha * (0.45f + 0.55f * share)));
            }
        });
        return column(words(name, text(theme::weightBold, accent, theme::textSm)).tall(16),
                      words(known ? std::format("{}%", static_cast<int>(std::lround(value * 100))) : "--", text(theme::weightBold, theme::onSurface, 20)).tall(26),
                      words(detail, text(theme::weightText, theme::onSurfaceVariant, theme::textSm - 1)).tall(14), Box().tall(4), std::move(graph).tall(20))
            .grow();
    };
    std::string gpu = temp(stats.gpuTemp);
    if (stats.vramTotal > 0) gpu += (gpu.empty() ? "" : " \u00b7 ") + std::format("{:.1f} GB", stats.vramUsed);
    return filled(row(part("CPU", stats.cpuKnown, stats.cpu, temp(stats.cpuTemp), stats.cpuHistory, theme::primary),
                      part("RAM", stats.memKnown, stats.mem, stats.memKnown ? std::format("{:.1f} / {:.0f} GB", stats.memUsed, stats.memTotal) : "", stats.memHistory,
                           theme::tertiary),
                      when(stats.gpuKnown, [&] { return part("GPU", true, stats.gpu, gpu, stats.gpuHistory, theme::tnGreen); }))
                      .spaced(12).padded(9, 14, 7, 14),
                  cardRadius, theme::surfaceContainerHigh);
}

// Sticks and memory cards: open one, or have it ready to be unplugged.
Box HubBuilder::drivesCard() {
    std::vector<Box> rows;
    for (const HubState::DriveRow& drive : hub.drives | std::views::take(4)) {
        const float dim = drive.volume.busy ? 0.6f : 1.0f;
        std::vector<Box> actions;
        if (!drive.volume.busy) {
            actions.push_back(roundButton({ControlKind::DriveOpen, drive.volume.id}, 38, glyphOpenFolder, 18, theme::primaryContainer, theme::onPrimaryContainer));
            if (drive.last)
                actions.push_back(roundButton({ControlKind::DriveEject, drive.volume.drive}, 38, glyphEject, 18, theme::surfaceContainerHighest, theme::onSurface));
        }
        rows.push_back(entry(glyph(glyphDrive, 22, theme::primary).wide(30), 8, words(drive.volume.name, text(theme::weightBold, theme::onSurface), dim),
                             words(drive.detail, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), dim).tall(18), 8, -1,
                             row(std::move(actions)).spaced(6).wide(82), 8)
                           .tall(driveRow).leaves(rows.empty() ? 0 : 3));
    }
    return filled(column(std::move(rows)).padded(4, 10, 4, 14), cardRadius, theme::surfaceContainerHigh);
}

// The player, over its cover blurred and dimmed.
Box HubBuilder::playerCard() {
    const MediaState& now = hub.media;
    const theme::Color accent = hub.tint ? hub.tint->accent : theme::primary;
    const theme::Color onAccent = hub.tint ? hub.tint->base : theme::onPrimary;
    const theme::Color shade = hub.tint ? hub.tint->base : theme::surfaceContainerHigh;

    std::vector<Box> players;
    for (const MediaState::Player& player : now.players) {
        const theme::Color ink = player.selected ? accent : theme::onSurfaceVariant;
        players.push_back(chip({ControlKind::Player, player.id}, player.name, 28 + static_cast<float>(player.name.size()) * 7.0f, 28,
                               player.selected ? faded(accent, 0.24f) : faded(theme::onSurface, 0.08f), ink, theme::weightText));
    }

    Box cover([this, &now](const Rect& r) {
        if (now.art) {
            b.layer->pictures.push_back({r, theme::shapeLg, now.art, alpha});
        } else {
            shape(r, theme::shapeLg, faded(theme::primaryContainer, alpha));
            label(r, theme::glyphMusic, iconSized(theme::onPrimaryContainer, 30), alpha);
        }
    });
    // Title and, under it, the artist, or the line being sung, for which the title moves up: it may wrap to two rows.
    const LyricView& lyric = hub.lyric;
    TextStyle line = text(theme::weightText, accent);
    if (lyric.loaded) {
        line.maxLines = 2;
        if (lyric.wordLit) {
            // Words already sung are bright; the rest waits in the muted colour.
            if (!lyric.text.empty()) line.color = theme::onSurfaceVariant;
            line.litBytes = lyric.litBytes;
            line.litColor = accent;
        }
    }
    Box song = column(words(now.title.empty() ? "Nothing playing" : now.title, text(theme::weightBold, theme::onSurface, 17)).tall(24),
                      words(lyric.loaded && !lyric.text.empty() ? lyric.text : now.artist, line).tall(lyric.loaded ? 40 : 20))
                   .spaced(lyric.loaded ? 3 : 4).padded(lyric.loaded ? 9 : 18, 0, 0, 0).grow();

    // The progress bar and the times.
    const bool known = now.length > 0;
    const double shown = hub.scrub ? *hub.scrub * now.length : now.position;
    const float fraction = known ? static_cast<float>(std::clamp(shown / now.length, 0.0, 1.0)) : 0.0f;
    const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
    // Text cannot be set against a right edge, so its box is as wide as the digits and colons are.
    const std::string whole = known ? duration(now.length) : "--:--";
    float wide = 0;
    for (const char c : whole) wide += c == ':' ? 3.4f : 7.2f;
    Box progress = column(Box([=, this, &now](const Rect& r) { b.progress(r, fraction, known, now.canSeek && known, alpha, accent, faded(theme::onSurface, 0.2f)); }).tall(20),
                          row(words(duration(shown), small).wide(70), space(), words(whole, small).wide(wide + 4)).padded(0, -4, 0, 0).tall(16));

    const auto transport = [&](ControlKind kind, float size, bool enabled, float resting, theme::Color color, theme::Color ink, const char* icon, float iconSize) {
        // One that cannot be used has no shape.
        if (!enabled) return glyph(icon, iconSize, ink, 0.38f).wide(size).tall(size);
        return roundButton({kind}, size, icon, iconSize, color, ink, true, resting);
    };
    const theme::Color none{0, 0, 0, 0};
    Box controls = row(space(),
                       transport(ControlKind::Shuffle, 38, true, 19, none, now.shuffle ? accent : theme::onSurfaceVariant, theme::glyphShuffle, 18),
                       transport(ControlKind::Previous, 42, now.canPrevious, 21, none, theme::onSurface, theme::glyphPrev, 20),
                       transport(ControlKind::Play, 56, now.canToggle, lerp(18, 28, clamp01(b.ui.playing())), accent, onAccent,
                                 now.playing ? theme::glyphPause : theme::glyphPlay, 26),
                       transport(ControlKind::Next, 42, now.canNext, 21, none, theme::onSurface, theme::glyphNext, 20),
                       transport(ControlKind::Repeat, 38, true, 19, none, now.repeat != 0 ? accent : theme::onSurfaceVariant,
                                 now.repeat == 2 ? theme::glyphRepeatOnce : theme::glyphRepeat, 18),
                       space())
                       .spaced(8).tall(56);

    return column(when(players.size() > 1, [&] { return row(std::move(players)).spaced(8).clipped().tall(28).leaves(2); }),
                  row(std::move(cover).wide(84), std::move(song)).spaced(16).tall(84), std::move(progress).leaves(6), std::move(controls))
        .spaced(14).padded(16)
        .drawn([=, this](const Rect& r) {
            shape(r, cardRadius, faded(theme::surfaceContainerHigh, alpha));
            // The blurred cover is a picture; pictures come after a layer's shapes, so
            // it gets a layer of its own and what lies over it another.
            layerTo(&b.scene.status);
            if (hub.blurred) b.scene.status.pictures.push_back({r, cardRadius, hub.blurred, alpha, true});
            layerTo(&b.scene.deviceList);
            shape(r, cardRadius, faded(shade, (hub.blurred ? 0.62f : 0.0f) * alpha));
        })
        .then([this] { layerTo(nullptr); });
}

// The power menu scales in from its top right corner, over everything.
void HubBuilder::powerMenu() {
    layerTo(&b.scene.top);
    const float a = clamp01(hub.power);
    constexpr float width = 208, rowHeight = 44, pitch = 46;
    const float scale = lerp(0.92f, 1.0f, a);
    const float full = 3 * rowHeight + 2 * 2 + 16;
    const float right = hubPanelWidth - hubMargin, top = hubMargin + hubBanner - 4;
    const Rect card = at(right - width * scale, top, width * scale, full * scale);
    shape({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, cardRadius + 1,
          faded(theme::outlineVariant, a));
    shape(card, cardRadius, faded(theme::surfaceContainerHighest, a));
    b.scene.hits.push_back({card, {ControlKind::PowerMenu}});

    struct Row {
        const char* title;
        const char* id;
        const char* glyph;
        bool danger;
    };
    const Row list[] = {{"Log out", "logout", glyphLogout, false},
                        {"Restart", "reboot", glyphRestart, false},
                        {"Power off", "poweroff", glyphPower, true}};
    for (int i = 0; i < 3; ++i) {
        const Row& row = list[i];
        const Control control{ControlKind::PowerAction, row.id};
        const Rect rect = at(right - width * scale + 8 * scale, top + (8 + i * pitch) * scale,
                             (width - 16) * scale, rowHeight * scale);
        const theme::Color content = row.danger ? theme::error : theme::onSurface;
        button(control, rect, b.pressedRadius(control, theme::shapeMd, theme::shapeSm),
               theme::surfaceContainerHighest, content, a);
        label({rect.x + 8, rect.y, 32, rect.height}, row.glyph,
              iconSized(row.danger ? theme::error : theme::onSurfaceVariant, 18), a);
        label({rect.x + 46, rect.y, rect.width - 54, rect.height}, row.title,
              text(theme::weightText, content), a, true);
    }
    layerTo(nullptr);
}

}  // namespace drawing

Scene layoutHub(float width, float height, const HubState& state, const Interaction& ui) {
    (void)width;
    HubBuilder builder{state, ui, height};
    builder.build();
    return std::move(builder.b.scene);
}
