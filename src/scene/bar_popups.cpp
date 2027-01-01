// The popups of the bar's right side: batteries, tray menus, volume and devices.
#include "popups.hpp"

using namespace drawing;

namespace {

constexpr float menuHeader = theme::trayHeader;
constexpr float menuListMax = theme::trayListMax;

constexpr float listWidth = 280;
constexpr float listRow = 32;
constexpr int listRows = 6;  // at most

constexpr float deviceRow = 30;  // a mouse or a headset in the battery popup
constexpr std::size_t deviceRowsMax = 6;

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

// ---- The cards of the battery and volume popups ----

// Each appears once the panel has grown over it. They are always in the same order from the top, whichever edge the bar is on.
// `control` is for the card as a whole, below what is in it.
Box PopupCards::card(Box inside, std::optional<Control> control) {
    return std::move(inside).drawn([this, control = std::move(control)](const Rect& r) {
        shape(r, cardRadius, faded(theme::surfaceContainerHigh, alpha));
        if (control && alpha > 0.5f) b.scene.hits.push_back({r, *control});
    }).seen([this](const Rect& r) {
        const float reach = b.state.atBottom ? b.surfaceHeight - r.y : r.y + r.height;
        // Wider than the panel while it is still narrow, but unseen until it fits.
        alpha = clamp01((open - 0.55f) / 0.35f) * clamp01((shown.height - reach + 4) / 12);
        return alpha > 0;
    });
}

void PopupCards::place(const Box& cards, const Rect& panel, float opened) {
    shown = panel;
    open = opened;
    const float top = b.state.atBottom ? b.surfaceHeight - barHeight - 4 - cards.height() : barHeight + 4;
    cards.place({panel.x + cardInset, top, panel.width - 2 * cardInset, cards.height()});
}

Box PopupCards::battery(const PowerState& power) {
    return column(when(power.available, [&] { return charge(power); }), when(!power.devices.empty(), [&] { return peripherals(power); }),
                  when(power.available && power.hasProfiles, [&] { return profiles(power); }))
        .spaced(theme::audioGap);
}

// What the machine's own battery has left and is doing.
Box PopupCards::charge(const PowerState& power) {
    using Status = PowerState::Status;
    const bool charging = power.status == Status::Charging;
    const bool low = power.status == Status::Discharging && power.percent <= 15;
    const theme::Color accent = charging ? theme::tnGreen : low ? theme::error : theme::primary;
    const char* headline = charging                              ? "Charging"
                           : power.status == Status::Discharging ? "On battery"
                           : power.status == Status::Full        ? "Fully charged"
                           : power.plugged                       ? "Plugged in"
                                                                 : "Battery";
    std::string detail;
    if (power.minutes >= 0) detail = durationText(power.minutes) + (charging ? " to full" : " left");
    else if (power.status == Status::NotCharging) detail = "Not charging";
    const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
    const std::string draw = power.watts > 0.05 ? std::format("{} {:.1f} W", charging ? "Charging at" : "Using", power.watts) : "";

    Box what = column(words(headline, text(theme::weightBold, theme::onSurface)).tall(18), words(detail, small).tall(16)).spaced(1).padded(2, 0, 0, 0).grow();
    return card(column(row(glyph(batteryGlyph(power.percent, charging), 32, accent).wide(36), Box().wide(4),
                           words(std::format("{}%", power.percent), text(theme::weightBold, theme::onSurface, 28)).wide(86), std::move(what))
                           .tall(40),
                       Box().tall(14), level(static_cast<float>(power.percent) / 100, 8, accent), Box().tall(10),
                       // What it gives or takes, and its health, which starts a little right of the middle.
                       row(words(draw, small).wide(48).grow(), when(power.health >= 0, [&] { return words(std::format("Health {}%", power.health), small).grow(); }))
                           .tall(20))
                    .padded(12, 14, 14, 14),
                Control{ControlKind::Panel});
}

// Mice, headsets and the like.
Box PopupCards::peripherals(const PowerState& power) {
    std::vector<Box> rows;
    for (const Peripheral& device : power.devices | std::views::take(deviceRowsMax)) {
        const bool low = device.percent <= 15 && !device.charging;
        Box name = words(device.name, text(theme::weightText, theme::onSurface)).grow();
        Box left = level(static_cast<float>(device.percent) / 100, 6, device.charging ? theme::tnGreen : low ? theme::error : theme::primary).wide(70);
        Box figure = words(std::format("{}%", device.percent), text(theme::weightBold, low ? theme::error : theme::onSurface, theme::textSm)).wide(36);
        rows.push_back(row(glyph(device.icon.empty() ? batteryGlyph(device.percent, device.charging) : bluetoothGlyph(device.icon), 18, theme::onSurfaceVariant).wide(24),
                           row(std::move(name), std::move(left), std::move(figure)).spaced(4).grow())
                           .spaced(6).tall(deviceRow));
    }
    return card(column(column(words("Devices", text(theme::weightBold, theme::onSurfaceVariant, theme::textSm)).tall(20)).padded(0, 0, 4, 2), std::move(rows))
                    .padded(8, 8, 8, 12),
                Control{ControlKind::Panel});
}

Box PopupCards::profiles(const PowerState& power) {
    struct Mode {
        const char *id, *name, *icon;
    };
    static constexpr Mode modes[] = {{"power-saver", "Saver", "\U000F032A"}, {"balanced", "Balanced", "\U000F05D1"}, {"performance", "Performance", "\U000F04C5"}};
    std::vector<Box> offered;
    for (const Mode& mode : modes) {
        if (std::ranges::find(power.profiles, mode.id) == power.profiles.end()) continue;
        const bool active = power.profile == mode.id;
        const theme::Color ink = active ? theme::onPrimaryContainer : theme::onSurfaceVariant;
        offered.push_back(pressed(column(glyph(mode.icon, 20, ink).tall(24), words(mode.name, text(theme::weightText, ink, theme::textSm), 1, false).tall(18)).spaced(1).padded(6, 0, 5, 0),
                                  {ControlKind::PowerProfile, mode.id}, active ? 20 : 14, active ? theme::primaryContainer : theme::surfaceContainerHighest, ink, true,
                                  theme::shapeXs)
                              .grow());
    }
    return card(column(column(words("Power profile", text(theme::weightBold, theme::onSurfaceVariant, theme::textSm)).tall(20)).padded(0, 0, 0, 4),
                       row(std::move(offered)).spaced(6).tall(54))
                    .spaced(2).padded(8, 10, 8, 10),
                Control{ControlKind::Panel});
}

Box PopupCards::volume() {
    return column(device(AudioTarget::Kind::Output), device(AudioTarget::Kind::Input), apps()).spaced(theme::audioGap);
}

// The default output or input: its name, the ⋮ button for choosing another, and its volume.
Box PopupCards::device(AudioTarget::Kind kind) {
    const bool out = kind == AudioTarget::Kind::Output;
    const std::string id = out ? "out" : "in";
    const AudioState* audio = b.state.audio;
    const bool connected = audio && audio->connected;
    const AudioDevice* device = !audio ? nullptr : out ? audio->output() : audio->input();
    const bool choices = connected && !(out ? audio->outputs : audio->inputs).empty();
    const theme::Color accent = out ? theme::primary : theme::tertiary;
    const std::string name = device       ? device->label
                             : !connected ? "No sound server"
                             : out        ? "No output device"
                                          : "No microphone";
    // The button the list of devices hangs from; its place is kept for that.
    const bool listed = b.ui.devicesOpen() && b.ui.devices() == (out ? Interaction::Devices::Output : Interaction::Devices::Input);
    Box menu = roundButton({ControlKind::DeviceMenu, id}, item, theme::glyphKebab, theme::iconMd, listed ? accent : theme::surfaceContainerHighest,
                           !listed ? theme::onSurface : out ? theme::onPrimary : theme::onTertiary, choices, listed ? theme::shapeSm : full, theme::shapeXs);
    menu = stack(std::move(menu)).drawn([this, out](const Rect& r) { (out ? outputMenu : inputMenu) = r; }).wide(item).tall(item);

    const float loud = device ? device->level : 0;
    const bool muted = device && device->muted;
    // Its name is as wide as it will be, so that it is not cut short while the panel grows.
    Box lines = column(words(out ? "Output" : "Input", text(theme::weightBold, accent, theme::textSm)).tall(16),
                       words(name, text(theme::weightText, device ? theme::onSurface : theme::onSurfaceVariant)).tall(18).wide(cardWidth - 14 - 48).side(Box::Side::Start))
                    .spaced(1).grow();
    return card(column(row(std::move(lines), column(std::move(menu)).padded(1, 0, 0, 0)).padded(0, 0, 0, 6).tall(39),
                       volumeRow(id, loud, muted, out ? volumeGlyph(loud, muted || !device) : muted || !device ? theme::glyphMicOff : theme::glyphMic, accent,
                                 out ? theme::primaryContainer : theme::tertiaryContainer, device != nullptr))
                    .padded(8).tall(cardHeight),
                device ? std::optional(Control{ControlKind::LevelArea, id}) : std::nullopt);
}

// A mute button, a slider and the figure.
Box PopupCards::volumeRow(const std::string& id, float loud, bool muted, const char* icon, theme::Color active, theme::Color rest, bool there) {
    Box slider([=, this](const Rect& r) { b.slider(r, loud, muted, {ControlKind::Level, id}, active, rest, 16, alpha, there); });
    return row(row(mute(id, muted, icon, there), std::move(slider).grow()).spaced(8).grow(), loudness(loud, muted, there)).spaced(4).tall(item);
}

Box PopupCards::loudness(float loud, bool muted, bool there) {
    return words(there ? percentage(loud) : "--", text(theme::weightBold, muted ? theme::outline : theme::onSurface, theme::textSm), there ? 1 : 0.38f, false).wide(44);
}

// A round button that turns squarer and red while muted.
Box PopupCards::mute(const std::string& id, bool muted, const char* glyph, bool enabled) {
    return roundButton({ControlKind::Mute, id}, item, glyph, theme::iconMd, muted ? theme::errorContainer : theme::surfaceContainerHighest,
                       muted ? theme::onErrorContainer : theme::onSurface, enabled, muted ? theme::shapeSm : full, theme::shapeXs);
}

// What apps are playing, each with its own volume. They all use the default output. The card grows and shrinks by rows, which
// need not be whole while it does.
Box PopupCards::apps() {
    static const std::vector<AudioStream> none;
    const std::vector<AudioStream>& playing = b.state.audio ? b.state.audio->apps : none;
    constexpr int most = theme::audioAppsShown;
    const int count = static_cast<int>(playing.size());
    const int hidden = b.scene.hiddenApps = std::max(0, count - most);
    const int first = std::clamp(b.ui.appScroll(), 0, hidden);
    const float rows = std::max(0.0f, b.ui.appRows());
    const float body = rows < 1 ? lerp(theme::audioEmptyRow, theme::audioAppRow, rows) : rows * theme::audioAppRow;

    std::vector<Box> list;
    if (count == 0) list.push_back(column(words("Nothing is playing", text(theme::weightText, theme::onSurfaceVariant), clamp01(1 - rows)).tall(theme::audioEmptyRow)).padded(0, 14));
    for (int i = 0; i < std::min(count - first, most); ++i)
        if (const float there = clamp01(rows - static_cast<float>(i)); there > 0) list.push_back(app(playing[static_cast<std::size_t>(first + i)], there));
    return card(column(row(words("Apps", text(theme::weightBold, theme::secondary, theme::textSm)).grow(), when(hidden > 0, [&] {
                               return words(std::format("{}\u2013{} of {}", first + 1, first + most, count), text(theme::weightText, theme::onSurfaceVariant, theme::textSm), 1, false).wide(120);
                           }))
                           .padded(0, 14).tall(16),
                       Box().tall(2), std::move(list))
                    .padded(8, 0, 0, 0).tall(theme::audioAppsFrame + body),
                Control{ControlKind::AppList});
}

Box PopupCards::app(const AudioStream& app, float there) {
    const std::string id = std::to_string(app.index);
    // The app's own icon left of its name, or its first letter when none is found.
    const auto found = b.state.appIcons.find(app.index);
    Box icon = found != b.state.appIcons.end()
                   ? picture(found->second, 4)
                   : filled(stack(words(initial(app.name), text(theme::weightBold, theme::onSecondaryContainer, theme::textSm), 1, false)), 5, theme::secondaryContainer);
    Box slider([this, &app, id](const Rect& r) { b.slider(r, app.level, app.muted, {ControlKind::Level, id}, theme::secondary, theme::secondaryContainer, 10, alpha, true); });
    return row(column(mute(id, app.muted, volumeGlyph(app.level, app.muted), true)).padded(5, 0, 0, 0),
               column(row(std::move(icon).wide(16).tall(16), words(app.name, text(theme::weightText, theme::onSurface, theme::textSm)).wide(cardWidth - 14 - 70))
                          .spaced(6).padded(0, 0, 0, 4).tall(18),
                      row(std::move(slider).grow(), loudness(app.level, app.muted, true)).spaced(4).tall(22))
                   .grow())
        .spaced(8).padded(2, 8, 2, 8).tall(theme::audioAppRow)
        .drawn([this, id, there](const Rect& r) {
            alpha *= there;
            if (alpha > 0.5f) b.scene.hits.push_back({r, {ControlKind::LevelArea, id}});
        })
        .then([this, there] { alpha /= there; });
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
