// The popups of the bar's right side: batteries, tray menus, volume and devices.
#include "builder.hpp"

using namespace drawing;

namespace {

constexpr float menuHeader = theme::trayHeader;
constexpr float menuListMax = theme::trayListMax;

constexpr float cardRadius = theme::shapeXl - cardInset;

constexpr float listWidth = 280;
constexpr float listRow = 32;
constexpr int listRows = 6;  // at most

// The submenu a path leads to, as far as it still exists, and how far that is.
std::pair<const TrayEntry*, std::size_t> follow(const TrayMenu& menu,
                                                const std::vector<int>& path) {
    const TrayEntry* at = &menu.root;
    std::size_t depth = 0;
    for (const int id : path) {
        const auto next = std::ranges::find_if(at->children, [id](const TrayEntry& entry) {
            return entry.id == id && entry.submenu;
        });
        if (next == at->children.end()) break;
        at = &*next;
        ++depth;
    }
    return {at, depth};
}

float rowsHeight(const std::vector<TrayEntry>& entries) {
    float height = 0;
    for (const TrayEntry& entry : entries) height += rowHeight(entry);
    return height;
}

}  // namespace

namespace drawing {

void Builder::powerCards(const Rect& shown, float open, const PowerState& power) {
    const float bodyHeight = powerBodyHeight(power);
    const float top = state.atBottom ? surfaceHeight - barHeight - 4 - bodyHeight : barHeight + 4;
    const float widthShown = clamp01((open - 0.55f) / 0.35f);
    const auto visible = [&](const Rect& card) {
        const float reach = state.atBottom ? surfaceHeight - card.y : card.y + card.height;
        return widthShown * clamp01((shown.height - reach + 4) / 12);
    };
    const auto cardAt = [&](float y, float tall) {
        return Rect{shown.x + cardInset, y, shown.width - 2 * cardInset, tall};
    };
    // y within a card, which counts from the card's top for either edge.
    const auto inCard = [&](const Rect& card, float y, float tall, float x, float wide) {
        return Rect{card.x + x, card.y + y, wide, tall};
    };

    using Status = PowerState::Status;
    float used = 0;  // how far down the cards are
    const Rect card = cardAt(top, powerCard);
    const float alpha = power.available ? visible(card) : 0.0f;
    if (power.available) used = powerCard + theme::audioGap;
    if (alpha > 0) {
        shapeOnScreen(card, cardRadius, faded(theme::surfaceContainerHigh, alpha));
        scene.hits.push_back({card, {ControlKind::Panel}});
        const bool charging = power.status == Status::Charging;
        const bool low = power.status == Status::Discharging && power.percent <= 15;
        const theme::Color accent = charging ? theme::tnGreen : low ? theme::error : theme::primary;
        // The glyph and the big number, then what the battery is doing.
        label(inCard(card, 12, 40, 14, 36), batteryGlyph(power.percent, charging),
              TextStyle{theme::fontIcon, 32, 400, accent, true}, alpha);
        label(inCard(card, 12, 40, 54, 90), std::format("{}%", power.percent),
              text(theme::weightBold, theme::onSurface, 28), alpha, true);
        std::string headline = power.status == Status::Charging      ? "Charging"
                               : power.status == Status::Discharging ? "On battery"
                               : power.status == Status::Full        ? "Fully charged"
                               : power.plugged                       ? "Plugged in"
                                                                     : "Battery";
        std::string detail;
        if (power.minutes >= 0)
            detail = durationText(power.minutes) + (charging ? " to full" : " left");
        else if (power.status == Status::NotCharging)
            detail = "Not charging";
        const float rightX = 140;
        const float rightW = card.width - rightX - 14;
        label(inCard(card, 14, 18, rightX, rightW), headline,
              text(theme::weightBold, theme::onSurface, theme::textMd), alpha, true);
        label(inCard(card, 33, 16, rightX, rightW), detail,
              text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
        // The charge, as a bar.
        const Rect track = inCard(card, 66, 8, 14, card.width - 28);
        shapeOnScreen(track, 4, faded(theme::surfaceContainerHighest, alpha));
        shapeOnScreen({track.x, track.y, std::max(8.0f, track.width * power.percent / 100.0f), track.height},
                      4, faded(accent, alpha));
        // Power drawn or taken, and the battery's health.
        std::string draw = power.watts > 0.05 ? std::format("{} {:.1f} W", charging ? "Charging at" : "Using", power.watts) : "";
        label(inCard(card, 84, 20, 14, card.width - 28), draw,
              text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
        if (power.health >= 0) {
            label(inCard(card, 84, 20, card.width / 2 + 24, card.width / 2 - 38), std::format("Health {}%", power.health),
                  text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
        }
    }

    if (!power.devices.empty()) {
        const float tall = devicesHeight(power);
        const Rect list = cardAt(top + used, tall);
        used += tall + theme::audioGap;
        const float dalpha = visible(list);
        if (dalpha > 0) {
            shapeOnScreen(list, cardRadius, faded(theme::surfaceContainerHigh, dalpha));
            scene.hits.push_back({list, {ControlKind::Panel}});
            label(inCard(list, 8, 20, 14, 160), "Devices",
                  text(theme::weightBold, theme::onSurfaceVariant, theme::textSm), dalpha, true);
            const std::size_t shownCount = std::min(power.devices.size(), deviceRowsMax);
            for (std::size_t i = 0; i < shownCount; ++i) {
                const Peripheral& device = power.devices[i];
                const float rowY = 32 + static_cast<float>(i) * deviceRow;
                const bool low = device.percent <= 15 && !device.charging;
                const theme::Color accent = device.charging ? theme::tnGreen : low ? theme::error : theme::primary;
                const char* kind = device.icon.empty() ? nullptr : bluetoothGlyph(device.icon);
                label(inCard(list, rowY, deviceRow, 12, 24), kind ? std::string(kind) : batteryGlyph(device.percent, device.charging),
                      TextStyle{theme::fontIcon, 18, 400, theme::onSurfaceVariant, true}, dalpha);
                label(inCard(list, rowY, deviceRow, 42, list.width - 42 - 120), device.name,
                      text(theme::weightText, theme::onSurface, theme::textMd), dalpha, true);
                const Rect track = inCard(list, rowY + deviceRow / 2 - 3, 6, list.width - 118, 70);
                shapeOnScreen(track, 3, faded(theme::surfaceContainerHighest, dalpha));
                shapeOnScreen({track.x, track.y, std::max(6.0f, track.width * static_cast<float>(device.percent) / 100.0f), track.height},
                              3, faded(accent, dalpha));
                label(inCard(list, rowY, deviceRow, list.width - 44, 36), std::format("{}%", device.percent),
                      text(theme::weightBold, low ? theme::error : theme::onSurface, theme::textSm), dalpha, true);
            }
        }
    }

    if (!(power.available && power.hasProfiles)) return;
    const Rect profiles = cardAt(top + used, powerProfiles);
    const float palpha = visible(profiles);
    if (palpha <= 0) return;
    shapeOnScreen(profiles, cardRadius, faded(theme::surfaceContainerHigh, palpha));
    scene.hits.push_back({profiles, {ControlKind::Panel}});
    label(inCard(profiles, 8, 20, 14, 160), "Power profile",
          text(theme::weightBold, theme::onSurfaceVariant, theme::textSm), palpha, true);
    struct Mode { const char* id; const char* name; const char* glyph; };
    static constexpr Mode modes[] = {{"power-saver", "Saver", "\U000F032A"},
                                     {"balanced", "Balanced", "\U000F05D1"},
                                     {"performance", "Performance", "\U000F04C5"}};
    std::vector<const Mode*> offered;
    for (const Mode& mode : modes)
        if (std::ranges::find(power.profiles, mode.id) != power.profiles.end()) offered.push_back(&mode);
    if (offered.empty()) return;
    const float gap = 6;
    const float each = (profiles.width - 20 - gap * static_cast<float>(offered.size() - 1)) /
                       static_cast<float>(offered.size());
    for (std::size_t i = 0; i < offered.size(); ++i) {
        const Mode& mode = *offered[i];
        const bool active = power.profile == mode.id;
        const Rect slot = inCard(profiles, 30, 54, 10 + static_cast<float>(i) * (each + gap), each);
        const Control choose{ControlKind::PowerProfile, mode.id};
        const theme::Color color = active ? theme::primaryContainer : theme::surfaceContainerHighest;
        const theme::Color ink = active ? theme::onPrimaryContainer : theme::onSurfaceVariant;
        if (palpha > 0.5f) {
            buttonOnScreen(choose, slot, pressedRadius(choose, active ? 20 : 14, theme::shapeXs), color, ink);
        } else {
            shapeOnScreen(slot, active ? 20 : 14, color);
        }
        label({slot.x, slot.y + 6, slot.width, 24}, mode.glyph, TextStyle{theme::fontIcon, 20, 400, ink, true}, palpha);
        label({slot.x, slot.y + 31, slot.width, 18}, mode.name,
              text(theme::weightText, ink, theme::textSm), palpha);
    }
}

// An app's menu: its name, or the submenu's with a way back, over the entries.
void Builder::trayMenu(const Rect& shown, float open) {
    const TrayMenu* menu = state.menu;
    const std::vector<int>& path = ui.menuPath();
    const float tall = trayMenuHeight(menu, path);
    const float top = state.atBottom ? surfaceHeight - barHeight - 4 - tall : barHeight + 4;
    const float widthShown = clamp01((open - 0.55f) / 0.35f);
    // Rows appear once the panel has grown over them.
    const auto visible = [&](const Rect& row) {
        const float reach = state.atBottom ? surfaceHeight - row.y : row.y + row.height;
        return widthShown * clamp01((shown.height - reach + 4) / 12);
    };
    if (widthShown > 0.5f) {
        scene.hits.push_back({{shown.x, top, shown.width, tall}, {ControlKind::TrayList}});
    }

    // A submenu slides in from the right, the way back from the left.
    const float slide = ui.menuSlide();
    const float settled = 1 - clamp01(std::abs(slide));
    const float offset = slide * 40;
    const float x = shown.x + cardInset;
    const float width = shown.width - 2 * cardInset;

    const auto [at, depth] = menu ? follow(*menu, path)
                                  : std::pair<const TrayEntry*, std::size_t>{nullptr, 0};
    const Rect header{x, top, width, menuHeader};
    const float headerAlpha = visible(header);
    std::string name;
    if (depth > 0) {
        name = at->label;
        const Control back{ControlKind::TrayBack};
        const Rect button{x, top + 2, item, item};
        const Radii radius = pressedRadius(back, full, theme::shapeSm);
        const theme::Color color = faded(theme::surfaceContainerHighest, headerAlpha);
        if (headerAlpha > 0.5f) {
            buttonOnScreen(back, button, radius, color, theme::onSurface);
        } else {
            shapeOnScreen(button, radius, color);
        }
        label(button, theme::glyphChevronLeft, icon(theme::onSurface), headerAlpha);
    } else {
        for (const TrayView& view : ui.tray()) {
            if (view.item.key == ui.menuItem()) name = view.item.title;
        }
    }
    const float nameLeft = depth > 0 ? item + 8.0f : 12.0f;
    label({x + nameLeft + offset, top + 2, width - nameLeft - 12, item}, name,
          text(theme::weightBold, theme::secondary), headerAlpha * settled, true);

    const float listTop = top + menuHeader;
    if (!at || !menu->loaded || at->children.empty()) {
        const Rect row{x, listTop, width, menuRow};
        label({x + 12 + offset, listTop, width - 24, menuRow},
              menu && !menu->loaded ? "Loading\u2026" : "No actions",
              text(theme::weightText, theme::onSurfaceVariant), visible(row) * settled, true);
        return;
    }

    const std::vector<TrayEntry>& entries = at->children;
    const float total = rowsHeight(entries);
    // The furthest it can be scrolled: until the last entry fits.
    float rest = total;
    std::size_t hidden = 0;
    while (rest > menuListMax && hidden + 1 < entries.size()) rest -= rowHeight(entries[hidden++]);
    scene.hiddenEntries = static_cast<int>(hidden);
    const std::size_t first =
        std::min(hidden, static_cast<std::size_t>(std::max(0, ui.menuScroll())));
    const bool leading = std::ranges::any_of(entries, [](const TrayEntry& entry) {
        return entry.mark != TrayEntry::Mark::None || entry.icon;
    });

    // A long menu leaves room for the mark of where in it this is.
    const float rowWidth = hidden > 0 ? width - 4 : width;
    float y = listTop;
    for (std::size_t i = first; i < entries.size(); ++i) {
        const float height = rowHeight(entries[i]);
        if (y + height > listTop + menuListMax + 0.5f) break;
        const Rect row{x + offset, y, rowWidth, height};
        const float alpha = visible(row) * settled;
        if (alpha > 0) menuEntry(entries[i], row, leading, alpha);
        y += height;
    }
    if (hidden > 0) {
        const float thumb = std::max(24.0f, menuListMax * menuListMax / total);
        const float along = (menuListMax - thumb) * first / hidden;
        const Rect mark{x + width - 1, listTop + along, 3, thumb};
        shapeOnScreen(mark, theme::shapeFull, faded(theme::outlineVariant, visible(mark)));
    }
}

void Builder::menuEntry(const TrayEntry& entry, const Rect& row, bool leading, float alpha) {
    if (entry.separator) {
        shapeOnScreen({row.x + 8, row.y + 4, row.width - 16, 1}, 0,
                      faded(theme::outlineVariant, alpha));
        return;
    }
    const Control control{entry.submenu ? ControlKind::TraySubmenu : ControlKind::TrayEntry,
                          std::to_string(entry.id)};
    const bool live = entry.enabled && alpha > 0.5f;
    if (live) {
        buttonOnScreen(control, row, pressedRadius(control, theme::shapeMd, theme::shapeSm),
                       faded(theme::surfaceContainer, alpha), theme::onSurface);
    }
    // Disabled entries are dimmed, as Material does.
    const float ink = entry.enabled ? alpha : alpha * 0.38f;
    const float textLeft = row.x + (leading ? 38 : 12);
    const float textRight = row.x + row.width - (entry.submenu ? 32 : 10);
    label({textLeft, row.y, textRight - textLeft, row.height}, entry.label,
          text(theme::weightText, theme::onSurface), ink, true);
    if (entry.submenu) {
        label({row.x + row.width - 30, row.y + 2, 24, item}, theme::glyphChevronRight,
              icon(theme::onSurfaceVariant), ink);
    }

    const Rect slot{row.x + 12, row.y + (row.height - 16) / 2, 16, 16};
    if (entry.mark == TrayEntry::Mark::None) {
        if (entry.icon) layer->pictures.push_back({slot, 0, entry.icon, ink});
        return;
    }
    // A box for something on or off, a circle for one of several.
    const bool radio = entry.mark == TrayEntry::Mark::Radio;
    const auto inset = [&](float by) {
        return Rect{slot.x + by, slot.y + by, slot.width - 2 * by, slot.height - 2 * by};
    };
    const float tint = live ? clamp01(theme::hoverLayer * ui.hoverAmount(control) +
                                      theme::pressLayer * ui.pressAmount(control))
                            : 0.0f;
    const theme::Color behind = theme::mix(theme::surfaceContainer, theme::onSurface, tint);
    shapeOnScreen(inset(1), radio ? theme::shapeFull : theme::shapeXs,
                  faded(entry.checked ? theme::primary : theme::outline, ink));
    if (radio) {
        shapeOnScreen(inset(3), theme::shapeFull, faded(behind, alpha));
        if (entry.checked) {
            shapeOnScreen(inset(5), theme::shapeFull, faded(theme::primary, ink));
        }
    } else if (entry.checked) {
        label(slot, theme::glyphCheck, icon(theme::onPrimary), ink);
    } else {
        shapeOnScreen(inset(3), 2, faded(behind, alpha));
    }
}

// The popup's cards, always in the same order from the top, whichever edge the
// bar is on. Each appears once the panel has grown over it.
void Builder::audioCards(const Rect& shown, float open) {
    const float stack = cardStack(ui.appRows());
    const float top = state.atBottom ? surfaceHeight - barHeight - 4 - stack : barHeight + 4;

    // Wider than the panel while it is still narrow, but unseen until it fits.
    const float widthShown = clamp01((open - 0.55f) / 0.35f);
    const auto visible = [&](const Rect& card) {
        const float reach =
            state.atBottom ? surfaceHeight - card.y : card.y + card.height;
        return widthShown * clamp01((shown.height - reach + 4) / 12);
    };
    const auto cardAt = [&](float y, float tall) {
        return Rect{shown.x + cardInset, y, shown.width - 2 * cardInset, tall};
    };

    const Rect output = cardAt(top, cardHeight);
    const Rect input = cardAt(top + cardHeight + theme::audioGap, cardHeight);
    const Rect apps =
        cardAt(top + 2 * (cardHeight + theme::audioGap), appsHeight(ui.appRows()));
    Rect outputButton{}, inputButton{};
    deviceCard(output, AudioTarget::Kind::Output, visible(output), outputButton);
    deviceCard(input, AudioTarget::Kind::Input, visible(input), inputButton);
    appsCard(apps, visible(apps));

    const float list = clamp01(ui.deviceList()) * widthShown;
    if (list > 0 && ui.devices() != Interaction::Devices::None) {
        deviceList(ui.devices() == Interaction::Devices::Input ? inputButton : outputButton,
                   list);
    }
}

// The default output or input: its name, the ⋮ button for choosing another, and
// its volume. `button` receives the ⋮ button's place.
void Builder::deviceCard(const Rect& card, AudioTarget::Kind kind, float alpha, Rect& button) {
    const bool out = kind == AudioTarget::Kind::Output;
    const std::string id = out ? "out" : "in";
    const AudioState* audio = state.audio;
    const bool connected = audio && audio->connected;
    const AudioDevice* device = !audio ? nullptr : out ? audio->output() : audio->input();
    const bool choices = connected && !(out ? audio->outputs : audio->inputs).empty();
    button = {card.x + card.width - 8 - item, card.y + 9, item, item};
    if (alpha <= 0) return;

    shapeOnScreen(card, cardRadius, faded(theme::surfaceContainerHigh, alpha));
    const bool live = alpha > 0.5f;
    if (live && device) scene.hits.push_back({card, {ControlKind::LevelArea, id}});

    const theme::Color accent = out ? theme::primary : theme::tertiary;
    label({card.x + 14, card.y + 8, 120, 16}, out ? "Output" : "Input",
          text(theme::weightBold, accent, theme::textSm), alpha, true);
    const std::string name = device       ? device->label
                             : !connected ? "No sound server"
                             : out        ? "No output device"
                                          : "No microphone";
    label({card.x + 14, card.y + 25, cardWidth - 14 - 48, 18}, name,
          text(theme::weightText, device ? theme::onSurface : theme::onSurfaceVariant), alpha,
          true);

    const Control menu{ControlKind::DeviceMenu, id};
    const bool listed = ui.devicesOpen() &&
                        ui.devices() == (out ? Interaction::Devices::Output
                                             : Interaction::Devices::Input);
    const theme::Color menuColor = listed ? accent : theme::surfaceContainerHighest;
    const theme::Color menuContent =
        !listed ? theme::onSurface : out ? theme::onPrimary : theme::onTertiary;
    const float radius = pressedRadius(menu, listed ? theme::shapeSm : full, theme::shapeXs);
    if (live && choices) {
        buttonOnScreen(menu, button, radius, faded(menuColor, alpha), menuContent);
    } else {
        shapeOnScreen(button, radius, faded(menuColor, alpha));
    }
    label(button, theme::glyphKebab, icon(menuContent), choices ? alpha : alpha * 0.38f);

    const float rowY = card.y + 47;
    const float level = device ? device->level : 0;
    const bool muted = device && device->muted;
    const char* glyph = out ? volumeGlyph(level, muted || !device)
                        : muted || !device ? theme::glyphMicOff
                                           : theme::glyphMic;
    muteButton({ControlKind::Mute, id}, {card.x + 8, rowY, item, item}, muted, glyph,
               device != nullptr, alpha);
    slider({card.x + 44, rowY, card.width - 44 - 56, item}, level, muted,
           {ControlKind::Level, id}, accent,
           out ? theme::primaryContainer : theme::tertiaryContainer, 16, alpha,
           device != nullptr);
    label({card.x + card.width - 52, rowY, 44, item}, device ? percentage(level) : "--",
          text(theme::weightBold, muted ? theme::outline : theme::onSurface, theme::textSm),
          device ? alpha : alpha * 0.38f);
}

// What apps are playing, each with its own volume. They all use the default
// output.
void Builder::appsCard(const Rect& card, float alpha) {
    static const std::vector<AudioStream> none;
    const std::vector<AudioStream>& apps = state.audio ? state.audio->apps : none;
    constexpr int shownRows = theme::audioAppsShown;
    const int count = static_cast<int>(apps.size());
    scene.hiddenApps = std::max(0, count - shownRows);
    if (alpha <= 0) return;

    shapeOnScreen(card, cardRadius, faded(theme::surfaceContainerHigh, alpha));
    const bool live = alpha > 0.5f;
    if (live) scene.hits.push_back({card, {ControlKind::AppList}});
    label({card.x + 14, card.y + 8, 120, 16}, "Apps",
          text(theme::weightBold, theme::secondary, theme::textSm), alpha, true);

    const int first = std::clamp(ui.appScroll(), 0, scene.hiddenApps);
    if (scene.hiddenApps > 0) {
        label({card.x + card.width - 134, card.y + 8, 120, 16},
              std::format("{}–{} of {}", first + 1, first + shownRows, count),
              text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
    }

    const float rows = std::max(0.0f, ui.appRows());
    if (count == 0) {
        label({card.x + 14, card.y + 26, cardWidth - 28, theme::audioEmptyRow},
              "Nothing is playing", text(theme::weightText, theme::onSurfaceVariant),
              alpha * clamp01(1 - rows), true);
        return;
    }
    for (int row = 0; row < std::min(count - first, shownRows); ++row) {
        const AudioStream& app = apps[first + row];
        const float shownRow = alpha * clamp01(rows - row);
        if (shownRow <= 0) continue;
        const std::string id = std::to_string(app.index);
        const float y = card.y + 26 + row * theme::audioAppRow;
        if (shownRow > 0.5f) {
            scene.hits.push_back(
                {{card.x, y, card.width, theme::audioAppRow}, {ControlKind::LevelArea, id}});
        }
        muteButton({ControlKind::Mute, id}, {card.x + 8, y + 7, item, item}, app.muted,
                   volumeGlyph(app.level, app.muted), true, shownRow);
        // The app's own icon left of its name, or its first letter when none is found.
        const float nameX = card.x + 70;
        const Rect icon{card.x + 48, y + 3, 16, 16};
        if (const auto found = state.appIcons.find(app.index); found != state.appIcons.end()) {
            (layer ? layer->pictures : scene.pictures).push_back({icon, 4, found->second, shownRow});
        } else {
            shapeOnScreen(icon, 5, faded(theme::secondaryContainer, shownRow));
            label(icon, initial(app.name),
                  text(theme::weightBold, theme::onSecondaryContainer, theme::textSm), shownRow);
        }
        label({nameX, y + 2, card.x + cardWidth - 14 - nameX, 18}, app.name,
              text(theme::weightText, theme::onSurface, theme::textSm), shownRow, true);
        slider({card.x + 44, y + 20, card.width - 44 - 56, 22}, app.level, app.muted,
               {ControlKind::Level, id}, theme::secondary, theme::secondaryContainer, 10,
               shownRow, true);
        label({card.x + card.width - 52, y + 20, 44, 22}, percentage(app.level),
              text(theme::weightBold, app.muted ? theme::outline : theme::onSurface,
                   theme::textSm),
              shownRow);
    }
}

// The devices to choose from, right under the ⋮ button that opened the list.
void Builder::deviceList(const Rect& button, float opacity) {
    const AudioState* audio = state.audio;
    if (!audio || !audio->connected) return;
    const bool out = ui.devices() == Interaction::Devices::Output;
    const std::vector<AudioDevice>& devices = out ? audio->outputs : audio->inputs;
    const std::string& chosen = out ? audio->defaultOutput : audio->defaultInput;
    const int count = static_cast<int>(devices.size());
    if (count == 0) return;
    layer = &scene.deviceList;

    // As many rows as fit between the button and the surface's edge.
    constexpr float pad = 6;
    const float y = button.y + button.height + 4;
    const int fit = static_cast<int>((surfaceHeight - y - 2 * pad - 2) / listRow);
    const int rows = std::min({count, listRows, std::max(fit, 1)});
    scene.hiddenDevices = count - rows;
    const int first = std::clamp(ui.deviceScroll(), 0, scene.hiddenDevices);
    // It unrolls downwards from the button.
    const float height = (2 * pad + rows * listRow) * lerp(0.7f, 1.0f, opacity);
    const Rect list{button.x + button.width - listWidth, y, listWidth, height};

    // A thin outline sets it apart from the card underneath.
    shapeOnScreen({list.x - 1, list.y - 1, list.width + 2, list.height + 2}, theme::shapeLg + 1,
                  faded(theme::outlineVariant, opacity));
    shapeOnScreen(list, theme::shapeLg, faded(theme::surfaceContainerHighest, opacity));
    const bool live = ui.devicesOpen() && opacity > 0.5f;
    if (live) {
        scene.pills.push_back(list);  // it may reach beyond the panel
        scene.popupPanels.push_back(list);  // and a click on it is not outside the popup
        scene.hits.push_back({list, {ControlKind::DeviceList}});
    }

    for (int row = 0; row < rows; ++row) {
        const AudioDevice& device = devices[first + row];
        const bool selected = device.name == chosen;
        const Rect rect{list.x + pad, list.y + pad + row * listRow, list.width - 2 * pad,
                        listRow};
        const float shownRow =
            opacity * clamp01((list.y + list.height - rect.y - rect.height / 2) / 16);
        const Control control{out ? ControlKind::OutputDevice : ControlKind::InputDevice,
                              device.name};
        const theme::Color color =
            selected ? theme::secondaryContainer : theme::surfaceContainerHighest;
        const theme::Color content =
            selected ? theme::onSecondaryContainer : theme::onSurface;
        const float radius = pressedRadius(control, theme::shapeMd, theme::shapeSm);
        if (live) {
            buttonOnScreen(control, rect, radius, faded(color, shownRow), content);
        } else {
            shapeOnScreen(rect, radius, faded(color, shownRow));
        }
        if (selected) {
            label({rect.x + 6, rect.y, 20, rect.height}, theme::glyphCheck, icon(content),
                  shownRow);
        }
        label({rect.x + 32, rect.y, listWidth - 2 * pad - 42, rect.height}, device.label,
              text(selected ? theme::weightBold : theme::weightText, content, theme::textSm),
              shownRow, true);
    }

    // A scroll bar when there are more.
    if (scene.hiddenDevices > 0) {
        const float track = height - 2 * pad - 8;
        const float thumb = track * rows / count;
        const float at = (track - thumb) * first / scene.hiddenDevices;
        shapeOnScreen({list.x + list.width - 4, list.y + pad + 4 + at, 2, thumb}, 1,
                      faded(theme::outline, opacity));
    }
    layer = &scene.status;
}

// A round button that turns squarer and red while muted.
void Builder::muteButton(const Control& control, const Rect& rect, bool muted, const char* glyph,
                         bool enabled, float alpha) {
    const theme::Color color = muted ? theme::errorContainer : theme::surfaceContainerHighest;
    const theme::Color content = muted ? theme::onErrorContainer : theme::onSurface;
    const float radius = pressedRadius(control, muted ? theme::shapeSm : full, theme::shapeXs);
    if (enabled && alpha > 0.5f) {
        buttonOnScreen(control, rect, radius, faded(color, alpha), content);
    } else {
        shapeOnScreen(rect, radius, faded(color, alpha));
    }
    label(rect, glyph, icon(content), enabled ? alpha : alpha * 0.38f);
}

// A volume slider in the same style as the progress bar, with a thicker track.
// While muted it loses its colour but stays usable.
void Builder::slider(const Rect& area, float level, bool muted, const Control& control,
                     theme::Color active, theme::Color rest, float thickness, float alpha,
                     bool enabled) {
    constexpr float handle = theme::sliderHandle;
    constexpr float gap = 4;
    const float y = area.y + (area.height - thickness) / 2;
    if (!enabled) {
        shapeOnScreen({area.x, y, area.width, thickness}, thickness / 2,
                      faded(theme::surfaceContainerHighest, alpha));
        return;
    }
    if (alpha > 0.5f) scene.hits.push_back({area, control});
    if (muted) {
        active = theme::outline;
        rest = theme::surfaceContainerHighest;
    }

    const float centre = area.x + handle / 2 + clamp01(level) * (area.width - handle);
    const auto segment = [&](float from, float to, bool left, theme::Color color) {
        if (to - from < 1) return;
        const float outer = std::min(thickness, to - from) / 2;
        const float inner = std::min(2.0f, outer);
        const Radii radii = left ? Radii{outer, inner, inner, outer}
                                 : Radii{inner, outer, outer, inner};
        shapeOnScreen({from, y, to - from, thickness}, radii, faded(color, alpha));
    };
    segment(area.x, centre - handle / 2 - gap, true, active);
    segment(centre + handle / 2 + gap, area.x + area.width, false, rest);

    // The handle narrows while held and grows a little under the pointer.
    const float held = ui.dragged() == control ? 1.0f : 0.0f;
    const float thin = lerp(handle, 2.0f, held);
    const float tall = std::min(area.height, thickness + 10) +
                       2 * clamp01(ui.hoverAmount(control));
    shapeOnScreen({centre - thin / 2, area.y + (area.height - tall) / 2, thin, tall}, thin / 2,
                  faded(muted ? theme::outline : active, alpha));
}

}  // namespace drawing

std::size_t trayMenuDepth(const TrayMenu* menu, const std::vector<int>& path) {
    return menu ? follow(*menu, path).second : 0;
}

float trayMenuHeight(const TrayMenu* menu, const std::vector<int>& path) {
    const float rows = menu ? rowsHeight(follow(*menu, path).first->children) : 0.0f;
    // A line of text stands in for a menu with nothing in it.
    return menuHeader + (rows > 0 ? std::min(rows, menuListMax) : menuRow);
}
