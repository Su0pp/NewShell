// The control centre's panel and its main page.
#include "hub.hpp"

using namespace drawing;

namespace {

constexpr float hubBanner = 68;
constexpr float hubRow = 60;
constexpr float hubTile = 68;
constexpr float driveRow = 52;
constexpr float levelPitch = 48;  // a slider's row in the card of both
constexpr float systemHeight = 96;  // the system card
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

    const float page = clamp01(hub.page);
    if (page < 0.99f) mainPage(1 - page, -hubShift * page);
    if (page > 0.01f) {
        if (hub.phonePage) {
            phonePage(page, hubShift * (1 - page));
        } else if (hub.wifiPage) {
            wifiPage(page, hubShift * (1 - page));
        } else {
            bluetoothPage(page, hubShift * (1 - page));
        }
    }
    if (hub.power > 0.01f) powerMenu();
}

// The banner: who is logged in, how long for, and the buttons. It is the coloured card of the panel.
void HubBuilder::banner(float y, float alpha, float dx) {
    shape(at(hubMargin, y, hubInner, hubBanner, dx), cardRadius,
          faded(theme::primaryContainer, alpha));
    const Rect avatar = at(hubMargin + 14, y + 13, 42, 42, dx);
    shape(avatar, 21, faded(theme::primary, alpha));
    label(avatar, glyphAccount, iconSized(theme::onPrimary, 24), alpha);

    const theme::Color ink = theme::onPrimaryContainer, quiet = theme::mix(theme::primaryContainer, ink, 0.12f);
    const float right = hubMargin + hubInner;
    const Control powerControl{ControlKind::HubPower}, lockControl{ControlKind::HubLock};
    const float powerOpen = clamp01(hub.power);
    const Rect powerRect = at(right - 14 - 40, y + 14, 40, 40, dx);
    const Rect lockRect = at(right - 14 - 40 - 8 - 40, y + 14, 40, 40, dx);
    button(lockControl, lockRect, b.pressedRadius(lockControl, 20, theme::shapeSm),
           quiet, ink, alpha);
    label(lockRect, glyphLock, iconSized(ink, 18), alpha);
    const Control wallpaperControl{ControlKind::HubWallpaper};
    const Rect wallpaperRect = at(right - 14 - 40 - 8 - 40 - 8 - 40, y + 14, 40, 40, dx);
    button(wallpaperControl, wallpaperRect,
           b.pressedRadius(wallpaperControl, 20, theme::shapeSm), quiet,
           ink, alpha);
    label(wallpaperRect, glyphImage, iconSized(ink, 18), alpha);
    const Control settingsControl{ControlKind::HubSettings};
    const Rect settingsRect = at(right - 14 - 40 - 3 * 48, y + 14, 40, 40, dx);
    button(settingsControl, settingsRect, b.pressedRadius(settingsControl, 20, theme::shapeSm), quiet,
           ink, alpha);
    label(settingsRect, "\U000F0493", iconSized(ink, 18), alpha);
    button(powerControl, powerRect,
           b.pressedRadius(powerControl, lerp(20, theme::shapeMd, powerOpen), theme::shapeSm),
           theme::mix(quiet, theme::errorContainer, powerOpen),
           powerOpen > 0.5f ? theme::onErrorContainer : ink, alpha);
    label(powerRect, glyphPower,
          iconSized(powerOpen > 0.5f ? theme::onErrorContainer : ink, 18),
          alpha);

    const float textX = hubMargin + 14 + 42 + 12;
    const float textWidth = (right - 14 - 40 - 3 * 48 - 8) - textX;
    label(at(textX, y + 14, textWidth, 22, dx), hub.user,
          text(theme::weightBold, ink, theme::textLg), alpha, true);
    label(at(textX, y + 36, textWidth, 18, dx), hub.uptime,
          text(theme::weightText, ink), alpha, true);
}

// The card with the volume and, where a screen can be dimmed, the brightness. Returns its height.
float HubBuilder::levels(float y, float alpha, float dx) {
    const float cardHeight = (hub.backlight ? 2 : 1) * levelPitch + 8;
    shape(at(hubMargin, y, hubInner, cardHeight, dx), cardRadius, faded(theme::surfaceContainerHigh, alpha));
    levelRow(y + 4 - (hubRow - levelPitch) / 2, true, alpha, dx);
    if (hub.backlight) levelRow(y + 4 + levelPitch - (hubRow - levelPitch) / 2, false, alpha, dx);
    return cardHeight;
}

// The volume row (with a mute button) or the brightness row.
void HubBuilder::levelRow(float y, bool volume, float alpha, float dx) {
    const AudioDevice* output = hub.audio ? hub.audio->output() : nullptr;
    const bool muted = volume && output && output->muted;
    const float level = volume ? (output ? output->level : 0) : hub.brightness;
    const Rect iconRect = at(hubMargin + 10, y + 10, 40, 40, dx);
    if (volume) {
        const Control mute{ControlKind::Mute, "out"};
        const theme::Color color = muted ? theme::surfaceContainerHighest : theme::primaryContainer;
        const theme::Color content = muted ? theme::onSurfaceVariant : theme::onPrimaryContainer;
        const float radius = b.pressedRadius(mute, muted ? theme::shapeMd : 20, theme::shapeSm);
        if (output) {
            button(mute, iconRect, radius, color, content, alpha);
        } else {
            shape(iconRect, radius, faded(color, alpha));
        }
        label(iconRect, volumeGlyph(level, muted || !output), iconSized(content, 20),
              output ? alpha : alpha * 0.38f);
    } else {
        label(iconRect, glyphBrightness, iconSized(theme::primary, 22), alpha);
    }
    const Control slider{ControlKind::Level, volume ? "out" : "bright"};
    const Rect area = at(hubMargin + 60, y + 12, hubInner - 60 - 64, 36, dx);
    b.slider(area, level, muted, slider, theme::primary, theme::surfaceContainerHighest, 16,
             alpha, !volume || output != nullptr);
    label(at(hubMargin + hubInner - 10 - 44, y, 44, hubRow, dx),
          volume && !output ? "--" : percentage(level), text(theme::weightText, theme::onSurface),
          alpha);
}

// A quick toggle: it fills and rounds more while on.
void HubBuilder::tile(const Rect& r, const char* id, const char* glyph, const std::string& title,
                      const std::string& status, float on, bool enabled, float alpha) {
    const Control control{ControlKind::Tile, id};
    const float t = clamp01(on);
    const theme::Color color = theme::mix(theme::surfaceContainerHigh, theme::primaryContainer, t);
    const theme::Color content = theme::mix(theme::onSurface, theme::onPrimaryContainer, t);
    const float radius = b.pressedRadius(control, lerp(cardRadius, theme::shapeXl, t),
                                         theme::shapeSm);
    if (enabled) {
        button(control, r, radius, color, content, alpha);
    } else {
        shape(r, radius, faded(color, alpha));
    }
    const float dim = enabled ? 1.0f : 0.5f;
    const theme::Color iconColor =
        theme::mix(theme::onSurfaceVariant, theme::onPrimaryContainer, t);
    label({r.x + 14, r.y, 30, r.height}, glyph, iconSized(iconColor, 22), alpha * dim);
    label({r.x + 52, r.y + 15, r.width - 52 - 10, 20}, title, text(theme::weightBold, content),
          alpha * dim, true);
    label({r.x + 52, r.y + 35, r.width - 52 - 10, 18}, status,
          text(theme::weightText, content, theme::textSm), alpha * 0.8f * dim, true);
}

// The player, over its cover blurred and dimmed. Returns its height.
float HubBuilder::playerCard(float y, float alpha, float dx) {
    const MediaState& now = hub.media;
    if (!now.available) return 0;
    const bool chips = now.players.size() > 1 && !cut.players;
    const float cardHeight = playerHeight();
    const Rect card = at(hubMargin, y, hubInner, cardHeight, dx);
    const theme::Color accent = hub.tint ? hub.tint->accent : theme::primary;
    const theme::Color onAccent = hub.tint ? hub.tint->base : theme::onPrimary;
    const theme::Color shade = hub.tint ? hub.tint->base : theme::surfaceContainerHigh;

    shape(card, cardRadius, faded(theme::surfaceContainerHigh, alpha));
    // The blurred cover is a picture; pictures come after a layer's shapes, so
    // it gets a layer of its own and what lies over it another.
    layerTo(&b.scene.status);
    if (hub.blurred) b.scene.status.pictures.push_back({card, cardRadius, hub.blurred, alpha, true});
    layerTo(&b.scene.deviceList);
    shape(card, cardRadius, faded(shade, (hub.blurred ? 0.62f : 0.0f) * alpha));

    const float left = hubMargin + 16;
    const float width = hubInner - 32;
    float row = y + 16;
    if (chips) {
        float x = left;
        for (const MediaState::Player& player : now.players) {
            const float chipWidth = 28 + static_cast<float>(player.name.size()) * 7.0f;
            if (x + chipWidth > left + width) break;
            const Control control{ControlKind::Player, player.id};
            const theme::Color color =
                player.selected ? faded(accent, 0.24f) : faded(theme::onSurface, 0.08f);
            const theme::Color content = player.selected ? accent : theme::onSurfaceVariant;
            const Rect rect = at(x, row, chipWidth, 28, dx);
            button(control, rect, b.pressedRadius(control, 14, theme::shapeSm), color, content,
                   alpha);
            label(rect, player.name, text(theme::weightText, content, theme::textSm), alpha);
            x += chipWidth + 8;
        }
        row += 28 + 14;
    }

    // Cover, title and, under it, the artist, or the line being sung. With lyrics the
    // title moves up to leave room for a line that wraps to two rows.
    const Rect cover = at(left, row, 84, 84, dx);
    if (now.art) {
        b.layer->pictures.push_back({cover, theme::shapeLg, now.art, alpha});
    } else {
        shape(cover, theme::shapeLg, faded(theme::primaryContainer, alpha));
        label(cover, theme::glyphMusic, iconSized(theme::onPrimaryContainer, 30), alpha);
    }
    const float textX = left + 84 + 16;
    const float textWidth = left + width - textX;
    const LyricView& lyric = hub.lyric;
    label(at(textX, row + (lyric.loaded ? 9 : 18), textWidth, 24, dx),
          now.title.empty() ? "Nothing playing" : now.title,
          text(theme::weightBold, theme::onSurface, 17), alpha, true);
    if (lyric.loaded) {
        // Words already sung are bright; the rest waits in the muted colour.
        TextStyle line = text(theme::weightText, lyric.wordLit && !lyric.text.empty()
                                                     ? theme::onSurfaceVariant
                                                     : accent);
        line.maxLines = 2;
        if (lyric.wordLit) {
            line.litBytes = lyric.litBytes;
            line.litColor = accent;
        }
        label(at(textX, row + 36, textWidth, 40, dx),
              lyric.text.empty() ? now.artist : lyric.text, line, alpha, true);
    } else {
        label(at(textX, row + 46, textWidth, 20, dx), now.artist, text(theme::weightText, accent),
              alpha, true);
    }
    row += 84 + 14;

    // The progress bar and the times.
    const bool known = now.length > 0;
    const double shown = hub.scrub ? *hub.scrub * now.length : now.position;
    const float fraction =
        known ? static_cast<float>(std::clamp(shown / now.length, 0.0, 1.0)) : 0.0f;
    b.progress(at(left, row, width, 20, dx), fraction, known, now.canSeek && known, alpha, accent,
               faded(theme::onSurface, 0.2f));
    const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
    label(at(left, row + 20, 70, 16, dx), duration(shown), small, alpha, true);
    // Text cannot be set against a right edge, so its box is as wide as the digits and colons are.
    const std::string whole = known ? duration(now.length) : "--:--";
    float wide = 0;
    for (const char c : whole) wide += c == ':' ? 3.4f : 7.2f;
    label(at(left + width - wide, row + 20, wide + 4, 16, dx), whole, small, alpha, true);
    row += 36 + 14;

    // Shuffle, previous, play or pause, next, repeat.
    const float centre = left + width / 2;
    const auto transport = [&](const Control& control, float cx, float size, bool enabled,
                               float radius, theme::Color color, theme::Color content,
                               const char* glyph, int glyphSize) {
        const Rect rect = at(cx - size / 2, row + (56 - size) / 2, size, size, dx);
        if (enabled) {
            button(control, rect, radius, color, content, alpha);
            label(rect, glyph, iconSized(content, glyphSize), alpha);
        } else {
            label(rect, glyph, iconSized(content, glyphSize), alpha * 0.38f);
        }
    };
    const Control previous{ControlKind::Previous}, play{ControlKind::Play},
        next{ControlKind::Next}, shuffle{ControlKind::Shuffle}, repeat{ControlKind::Repeat};
    const theme::Color none{0, 0, 0, 0};
    // Sizes and the 8 px gaps are bar-new's.
    transport(shuffle, centre - 105, 38, true, b.pressedRadius(shuffle, 19, theme::shapeSm), none,
              now.shuffle ? accent : theme::onSurfaceVariant, theme::glyphShuffle, 18);
    transport(previous, centre - 57, 42, now.canPrevious,
              b.pressedRadius(previous, 21, theme::shapeSm), none, theme::onSurface,
              theme::glyphPrev, 20);
    transport(play, centre, 56, now.canToggle,
              b.pressedRadius(play, lerp(18, 28, clamp01(b.ui.playing())), theme::shapeSm),
              accent, onAccent, now.playing ? theme::glyphPause : theme::glyphPlay, 26);
    transport(next, centre + 57, 42, now.canNext, b.pressedRadius(next, 21, theme::shapeSm), none,
              theme::onSurface, theme::glyphNext, 20);
    transport(repeat, centre + 105, 38, true, b.pressedRadius(repeat, 19, theme::shapeSm), none,
              now.repeat != 0 ? accent : theme::onSurfaceVariant,
              now.repeat == 2 ? theme::glyphRepeatOnce : theme::glyphRepeat, 18);
    layerTo(nullptr);
    return cardHeight;
}

// Processor, memory and graphics card: a figure, a line of detail and a graph of the last
// seconds each. A card the machine has no figure for (no graphics card we can read) is left out.
void HubBuilder::systemCard(float y, float alpha, float dx) {
    const SystemStats& stats = *hub.system;
    const Rect card = at(hubMargin, y, hubInner, systemHeight, dx);
    shape(card, cardRadius, faded(theme::surfaceContainerHigh, alpha));
    struct Column {
        const char* name;
        bool known;
        float value;
        std::string detail;
        const std::deque<float>* history;
        theme::Color accent;
    };
    const auto temp = [](int celsius) { return celsius >= 0 ? std::format("{}\u00b0C", celsius) : std::string(); };
    std::vector<Column> columns;
    columns.push_back({"CPU", stats.cpuKnown, stats.cpu, temp(stats.cpuTemp), &stats.cpuHistory, theme::primary});
    columns.push_back({"RAM", stats.memKnown, stats.mem,
                       stats.memKnown ? std::format("{:.1f} / {:.0f} GB", stats.memUsed, stats.memTotal) : "",
                       &stats.memHistory, theme::tertiary});
    if (stats.gpuKnown) {
        std::string detail = temp(stats.gpuTemp);
        if (stats.vramTotal > 0) {
            if (!detail.empty()) detail += " \u00b7 ";
            detail += std::format("{:.1f} GB", stats.vramUsed);
        }
        columns.push_back({"GPU", true, stats.gpu, detail, &stats.gpuHistory, theme::tnGreen});
    }
    const float pad = 14, gap = 12;
    const float each = (card.width - 2 * pad - gap * static_cast<float>(columns.size() - 1)) /
                       static_cast<float>(columns.size());
    for (std::size_t i = 0; i < columns.size(); ++i) {
        const Column& column = columns[i];
        const float x = hubMargin + pad + static_cast<float>(i) * (each + gap);
        label(at(x, y + 9, each, 16, dx), column.name,
              text(theme::weightBold, column.accent, theme::textSm), alpha, true);
        label(at(x, y + 25, each, 26, dx),
              column.known ? std::format("{}%", static_cast<int>(std::lround(column.value * 100))) : "--",
              text(theme::weightBold, theme::onSurface, 20), alpha, true);
        label(at(x, y + 51, each, 14, dx), column.detail,
              text(theme::weightText, theme::onSurfaceVariant, theme::textSm - 1), alpha, true);
        // The last samples as thin columns, newest at the right.
        const float graphTop = y + 69, graphHeight = 20;
        const std::size_t slots = SystemStats::history;
        const float step = each / static_cast<float>(slots);
        const std::size_t have = column.history->size();
        shape(at(x, graphTop + graphHeight - 1, each, 1, dx), 0.5f, faded(theme::outlineVariant, alpha));
        for (std::size_t k = 0; k < have; ++k) {
            const float value = std::clamp((*column.history)[k], 0.0f, 1.0f);
            const float bar = std::max(2.0f, value * graphHeight);
            const std::size_t slot = slots - have + k;
            shape(at(x + static_cast<float>(slot) * step, graphTop + graphHeight - bar, std::max(1.0f, step - 1), bar, dx), 1,
                  faded(column.accent, alpha * (0.45f + 0.55f * value)));
        }
    }
}

// The phone on the main page: how it is doing, and what is wanted of it most.
float HubBuilder::phoneCard(float y, float alpha, float dx) {
    if (!hub.phone.installed) return 0;
    const PhoneDevice* device = hub.phone.main();
    const auto asks = std::ranges::find(hub.phone.devices, PhoneDevice::Pairing::Asks, &PhoneDevice::pairing);
    if (asks != hub.phone.devices.end()) device = &*asks;
    const Control card{ControlKind::PhoneCard};
    const Rect rect = at(hubMargin, y, hubInner, hubRow, dx);
    button(card, rect, b.pressedRadius(card, cardRadius, theme::shapeSm), theme::surfaceContainerHigh, theme::onSurface, alpha);
    const bool here = device && device->connected();
    label(at(hubMargin + 14, y, 30, hubRow, dx), device ? phoneGlyph(device->kind) : theme::glyphPhone,
          iconSized(here ? theme::primary : theme::onSurfaceVariant, 22), alpha);
    struct Do {
        const char *verb, *glyph;
        bool can;
    };
    const Do all[] = {{"ring", "\U000F009E", here && device->rings}, {"files", "\U000F0552", here && device->takesFiles}, {"clipboard", "\U000F014C", here && device->takesClipboard}};
    float x = hubMargin + hubInner - 11;
    for (auto it = std::rbegin(all); it != std::rend(all); ++it) {
        if (!it->can) continue;
        x -= 38;
        const Control act{ControlKind::PhoneAction, std::string(it->verb) + ":" + device->id};
        const Rect r = at(x, y + 11, 38, 38, dx);
        button(act, r, b.pressedRadius(act, 19, theme::shapeSm), theme::surfaceContainerHighest, theme::onSurface, alpha);
        label(r, it->glyph, iconSized(theme::onSurface, 18), alpha);
        x -= 6;
    }
    const float room = x - 4 - (hubMargin + 52);
    label(at(hubMargin + 52, y + 11, room, 20, dx), device ? device->name : "Phone", text(theme::weightBold, theme::onSurface), alpha, true);
    label(at(hubMargin + 52, y + 31, room, 18, dx), device ? phoneStatus(*device) : "Pair one with KDE Connect",
          text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
    return hubRow + hubGap;
}

// Sticks and memory cards: open one, or have it ready to be unplugged. Returns the height it took.
float HubBuilder::drivesCard(float y, float alpha, float dx) {
    if (hub.drives.empty()) return 0;
    constexpr float row = driveRow;
    const std::size_t count = std::min(hub.drives.size(), cut.drives);
    const float cardHeight = drivesHeight();
    shape(at(hubMargin, y, hubInner, cardHeight, dx), cardRadius, faded(theme::surfaceContainerHigh, alpha));
    for (std::size_t i = 0; i < count; ++i) {
        const HubState::DriveRow& drive = hub.drives[i];
        const float top = y + 4 + static_cast<float>(i) * row;
        label(at(hubMargin + 14, top, 30, row, dx), glyphDrive, iconSized(theme::primary, 22), alpha);
        const float dim = drive.volume.busy ? 0.6f : 1.0f;
        label(at(hubMargin + 52, top + 8, hubInner - 52 - 100, 20, dx), drive.volume.name, text(theme::weightBold, theme::onSurface),
              alpha * dim, true);
        label(at(hubMargin + 52, top + 27, hubInner - 52 - 100, 18, dx), drive.detail,
              text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha * dim, true);
        if (drive.volume.busy) continue;
        const float right = hubMargin + hubInner - 10;
        if (drive.last) {
            const Control eject{ControlKind::DriveEject, drive.volume.drive};
            const Rect r = at(right - 38, top + 7, 38, 38, dx);
            button(eject, r, b.pressedRadius(eject, 19, theme::shapeSm), theme::surfaceContainerHighest, theme::onSurface, alpha);
            label(r, glyphEject, iconSized(theme::onSurface, 18), alpha);
        }
        const Control open{ControlKind::DriveOpen, drive.volume.id};
        const Rect r = at(right - 38 - 6 - 38, top + 7, 38, 38, dx);
        button(open, r, b.pressedRadius(open, 19, theme::shapeSm), theme::primaryContainer, theme::onPrimaryContainer, alpha);
        label(r, glyphOpenFolder, iconSized(theme::onPrimaryContainer, 18), alpha);
    }
    return cardHeight + hubGap;
}

float HubBuilder::playerHeight() const {
    if (!hub.media.available) return 0;
    const bool chips = hub.media.players.size() > 1 && !cut.players;
    return 16 + (chips ? 28 + 14 : 0) + 84 + 14 + 36 + 14 + 56 + 16;
}

float HubBuilder::drivesHeight() const {
    return hub.drives.empty() ? 0 : static_cast<float>(std::min(hub.drives.size(), cut.drives)) * driveRow + 8;
}

// Decides what to leave out so that the cards from `y` on, and the notifications' heading, end above the panel's edge.
void HubBuilder::makeRoom(float y) {
    const auto fits = [&] {
        float end = y;
        if (hub.phone.installed && !cut.phone) end += hubRow + hubGap;
        if (hub.system && !cut.system) end += systemHeight + hubGap;
        if (const float drives = drivesHeight(); drives > 0) end += drives + hubGap;
        if (const float player = playerHeight(); player > 0) end += player + hubGap;
        return end + 6 + 32 + hubMargin <= height;
    };
    cut = {};
    if (!fits()) cut.system = true;
    if (!fits()) cut.players = true;
    if (!fits()) cut.drives = 1;
    if (!fits()) cut.phone = true;
}

void HubBuilder::mainPage(float alpha, float dx) {
    float y = hubMargin;
    banner(y, alpha, dx);
    y += hubBanner + hubGap;
    y += levels(y, alpha, dx) + hubGap;

    const float half = (hubInner - hubGap) / 2;
    const BluetoothState& bt = hub.bluetooth;
    std::string btStatus = !bt.available ? "No adapter" : !bt.powered ? "Off" : "On";
    if (bt.available && bt.powered) {
        int connected = 0;
        const BluetoothState::Device* first = nullptr;
        for (const auto& device : bt.devices) {
            if (!device.connected) continue;
            if (!first) first = &device;
            ++connected;
        }
        if (connected == 1) btStatus = first->name;
        if (connected > 1) btStatus = std::to_string(connected) + " connected";
    }
    const Rect wifi = at(hubMargin, y, half, hubTile, dx);
    const Rect bluetooth = at(hubMargin + half + hubGap, y, half, hubTile, dx);
    const Rect dnd = at(hubMargin, y + hubTile + hubGap, half, hubTile, dx);
    const Rect night = at(hubMargin + half + hubGap, y + hubTile + hubGap, half, hubTile, dx);
    const WifiState& wf = hub.wifi;
    std::string wifiStatus = !wf.available ? "Unavailable" : !wf.enabled ? "Off" : "On";
    if (wf.available && wf.enabled) {
        if (const auto* busy = wf.connecting()) {
            wifiStatus = "Connecting\u2026";
            (void)busy;
        } else if (const auto* active = wf.active()) {
            wifiStatus = active->ssid;
        }
    }
    // A cable counts when no Wi-Fi is in use, and a VPN is worth knowing about either way.
    const LinksState::Link* cable = hub.links.wired();
    const bool byCable = cable && !wf.active();
    if (byCable) wifiStatus = "Wired";
    else if (!wf.available && !hub.links.links.empty()) wifiStatus = "Not connected";
    if (hub.links.vpn()) wifiStatus += " \u00b7 VPN";
    const auto* wifiActive = wf.active();
    tile(wifi, "wifi",
         byCable                      ? glyphCable
         : !wf.available || !wf.enabled ? glyphWifiOff
         : wifiActive                 ? wifiGlyph(wifiActive->strength, false)
                                      : glyphWifi,
         wf.available && !byCable ? "Wi-Fi" : "Network", wifiStatus, hub.tiles[0], wf.available || !hub.links.links.empty(), alpha);
    tile(bluetooth, "bluetooth",
         bt.available && bt.powered ? theme::glyphBluetooth : theme::glyphBluetoothOff,
         "Bluetooth", btStatus, hub.tiles[1], bt.available, alpha);
    tile(dnd, "dnd", hub.dnd ? glyphBellOff : glyphBell, "Do not disturb",
         hub.dnd ? "On" : "Off", hub.tiles[2], true, alpha);
    tile(night, "night", glyphNight, "Night mode", hub.night ? "On" : "Off", hub.tiles[3], true,
         alpha);
    const float third = y + 2 * (hubTile + hubGap);
    tile(at(hubMargin, third, half, hubTile, dx), "game", theme::glyphGamepad, "Game mode",
         hub.gameAuto ? "On (fullscreen)" : hub.game ? "On" : "Off", hub.tiles[4], true, alpha);
    tile(at(hubMargin + half + hubGap, third, half, hubTile, dx), "caffeine", theme::glyphCoffee,
         "Caffeine", !hub.caffeineAvailable ? "Unavailable" : hub.caffeine ? "On" : "Off", hub.tiles[5],
         hub.caffeineAvailable, alpha);
    y += 3 * hubTile + 3 * hubGap;

    makeRoom(y);
    if (!cut.phone) y += phoneCard(y, alpha, dx);
    if (hub.system && !cut.system) {
        systemCard(y, alpha, dx);
        y += systemHeight + hubGap;
    }
    y += drivesCard(y, alpha, dx);
    const float player = playerCard(y, alpha, dx);
    if (player > 0) y += player + hubGap;
    notifications(y + 6, alpha, dx);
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
