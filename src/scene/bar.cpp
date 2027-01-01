// The bar: workspaces, the window, the middle pill and the pills at the right.
#include "popups.hpp"

using namespace drawing;

namespace {

constexpr float itemTop = padding;

constexpr float calendarBare = 224;  // the calendar popup's height with no player under the month (6 week rows + padding)
// The visualizer in the pill and in the calendar popup.
constexpr float meterBar = 2;
constexpr float meterWidth = meterBar + (config::visualizerBars - 1) * 3.0f;
constexpr float meterHeight = 20;

// The right pill: tray icons, volume and the control centre button.
constexpr float trayIcon = 16;
constexpr float traySlot = trayIcon + 8;  // an icon's room, which takes clicks
constexpr float volumeChip = 76;
constexpr float hubPill = barHeight;  // the control centre's pill at the far right
constexpr float pillGap = 8;          // between it and the tray pill

// The centre pill and the widest it gets, which the active window pill keeps clear of.
constexpr float centreDate = 82;  // the date's room, left of the time
constexpr float centreChip = 88;
constexpr float centreTitle = 104;
constexpr float centrePlain = 2 * padding + centreDate + centreChip + 10 + item + 8 + centreTitle + 12 +
                              3 * item + 2 * spacing;
constexpr float centreBare = 2 * padding + centreDate + centreChip;  // the date and time alone, with no player
constexpr float centreMeterSlot = meterWidth + 8;  // what the visualizer adds
constexpr float centreWidest =
    std::max({centrePlain + centreMeterSlot, float(theme::clockPopupWidth),
              float(theme::mediaPopupWidth)});
// The active window pill: the app's icon and the window's title.
constexpr float windowIcon = 20;
constexpr float windowGap = 6;      // icon to title
constexpr float windowMax = 300;    // widest it gets
constexpr float windowLeast = 2 * padding + item + 40;  // narrower than this and it is left out

// The battery pill left of the tray pill, which grows into the battery popup.
constexpr float batteryChip = 70;
constexpr float powerWidth = 300;

// The closed right pill: it widens with each tray icon.
float statusWidth(const Interaction& ui, const BarState& state) {
    float icons = 0;
    for (const TrayView& view : ui.tray()) icons += std::max(0.0f, view.present.value());
    // A little more room before the first icon than around the buttons.
    return 2 * padding + 6 * std::min(1.0f, icons) + icons * traySlot + volumeChip + (state.power ? batteryChip + 4 : 0.0f);
}

}  // namespace

namespace drawing {

// Workspaces: the current one stretches and takes the primary colour. They grow
// in when they get their first window and shrink away when they empty.
float Builder::workspaces() {
    // Dots at rest; hovering the pill swells them into circles that show their numbers.
    const float hover = clamp01(ui.workspaceHover());
    constexpr float gap = 6, inner = 12;
    const float dot = lerp(12.0f, 22.0f, hover);
    const float active = lerp(28.0f, 36.0f, hover);
    const auto& views = ui.workspaces();
    if (views.empty()) return 0;

    const auto itemWidth = [&](const WorkspaceView& view) {
        return std::max(0.0f, lerp(dot, active, view.selected.value()) * view.present.value());
    };

    float content = -gap;
    int staying = 0;
    for (const WorkspaceView& view : views) {
        content += itemWidth(view) + gap * std::max(0.0f, view.present.value());
        if (view.present.target() > 0) ++staying;
    }
    workspaceEdge = std::max(barHeight, 2 * inner + content);
    pill({0, 0, workspaceEdge, barHeight}, theme::shapeFull);
    scene.workspacePill = place({0, 0, workspaceEdge, barHeight});

    float x = inner;
    for (const WorkspaceView& view : views) {
        const float present = clamp01(view.present.value());
        const float width = itemWidth(view);
        const float tall = dot * present;
        const Rect rect{whole(x), (barHeight - tall) / 2, width, tall};
        const float slotStart = x - gap / 2;
        x += width + gap * std::max(0.0f, view.present.value());

        const Control control{ControlKind::Workspace, view.item.key};
        const float selected = clamp01(view.selected.value());
        const theme::Color color =
            theme::mix(theme::onSurfaceVariant, theme::primary, selected);

        if (view.present.target() > 0) {
            const Rect placed = place(rect);
            buttonOnScreen(control, placed, pressedRadius(control, full, theme::shapeSm), color,
                           theme::onPrimary);
            // The dots are tiny, so the whole slot takes the click.
            scene.hits.push_back({place({slotStart, 0, width + gap, barHeight}), control});
        } else {
            shape(rect, full, color);  // on its way out: not clickable
        }

        // The number appears with the hover. Two fixed colours that cross-fade.
        const Rect placed = place(rect);
        const float opacity = clamp01(2 * present - 1) * hover;
        const Rect box{placed.x + (placed.width - 36) / 2, placed.y, 36, placed.height};
        label(box, view.item.label, text(theme::weightBold, theme::surfaceContainerHigh, theme::textSm),
              opacity * (1 - selected));
        label(box, view.item.label, text(theme::weightBold, theme::onPrimary, theme::textSm),
              opacity * selected);
    }

    // The width at rest, which does not wobble while the springs move.
    return staying ? 2 * inner + 28 + (staying - 1) * (12 + gap) : 0;
}

// The focused window: the app's icon and the window's title, in a pill after the
// workspaces. It keeps clear of the widest the centre pill gets.
void Builder::window(float barWidth) {
    const WindowView* view = ui.window();
    const float present = clamp01(ui.windowPresent());
    if (!view || present <= 0.01f) return;

    const float x = workspaceEdge > 0 ? whole(workspaceEdge + theme::pillGap) : 0;
    const float room = std::min(
        windowMax, (barWidth - centreWidest - (state.lyricsRoom ? pillLyricGrow : 0.0f)) / 2 - theme::pillGap - x);
    if (room < windowLeast) return;

    const float textStart = padding + item + windowGap;
    const float wanted = textStart + std::max(0.0f, ui.windowTitleWidth()) + padding + 4;
    const float width = std::clamp(wanted, windowLeast, room) * present;
    pill({x, 0, width, barHeight}, theme::shapeFull);

    // The contents fade in once the pill is wide enough to hold them.
    const float opacity = clamp01(2 * present - 1);
    const Rect slot = place({x + padding, itemTop, item, item});
    const float size = windowIcon;
    const Rect picture{slot.x + (slot.width - size) / 2, slot.y + (slot.height - size) / 2, size,
                       size};
    if (view->icon) {
        scene.pictures.push_back({picture, 0, view->icon, opacity});
    } else {
        // No icon to show: the first letter of the app's name.
        shapeOnScreen(picture, theme::shapeFull, faded(theme::primaryContainer, opacity));
        label(picture, initial(view->item.appId.empty() ? view->item.title : view->item.appId),
              text(theme::weightBold, theme::onPrimaryContainer, 11), opacity);
    }
    const float textWidth = std::max(0.0f, width - textStart - padding - 4);
    label(place({x + textStart, 0, textWidth, barHeight}),
          view->item.title.empty() ? view->item.appId : view->item.title, windowTitleStyle(),
          opacity, true);
}

}  // namespace drawing

namespace {

// The red pill with the recording time, left of the tray pill. A click stops the recording.
constexpr float recordingPill = 96;

}  // namespace

namespace drawing {

// The tray pill's width right now: closed, or wider while a popup grows out of it.
float Builder::statusPillWidth() const {
    const float closed = statusWidth(ui, state);
    const float audioRoom = std::max(audioWidth, closed) - closed;
    const float menuRoom = std::max(menuWidth, closed) - closed;
    const float powerRoom = std::max(powerWidth, closed) - closed;
    const float powerSpring = state.power ? ui.powerPopup() : 0.0f;
    return closed + ui.audioPopup() * audioRoom + ui.trayPopup() * menuRoom + powerSpring * powerRoom;
}

void Builder::recording(float fullWidth) {
    if (!state.recording) return;
    layer = &scene.status;
    // Left of the tray pill, and out of the way of a popup growing from it.
    const float right = fullWidth - hubPill - pillGap - statusPillWidth() - pillGap;
    const Rect panel{whole(right - recordingPill), 0, recordingPill, barHeight};
    pill(panel, barHeight / 2, {ControlKind::Panel});
    const Control control{ControlKind::Recording};
    const Rect chip = button(control, {panel.x + 4, itemTop, panel.width - 8, item}, pressedRadius(control, full, theme::shapeXs),
                             theme::errorContainer, theme::onErrorContainer);
    const int seconds = *state.recording;
    // The dot beats once a second.
    const float beat = seconds % 2 == 0 ? 1.0f : 0.35f;
    shapeOnScreen({chip.x + 12, chip.y + (chip.height - 10) / 2, 10, 10}, 5, faded(theme::error, beat));
    label({chip.x + 28, chip.y, chip.width - 32, chip.height}, [&] {
              const int h = seconds / 3600, m = seconds / 60 % 60, sec = seconds % 60;
              return h > 0 ? std::format("{}:{:02}:{:02}", h, m, sec) : std::format("{}:{:02}", m, sec);
          }(),
          text(theme::weightBold, theme::onErrorContainer), 1.0f);
}

}  // namespace drawing

namespace {

// The mark for a microphone or camera in use, left of the others. Pointing at it makes room for the names.
constexpr float privacySlot = 26;

float privacyWidth(const BarState& state) {
    const int marks = (state.microphone.shown ? 1 : 0) + (state.camera.shown ? 1 : 0);
    return marks == 0 ? 0.0f : 8 + 8 + static_cast<float>(marks) * privacySlot;
}

}  // namespace

namespace drawing {

void Builder::privacy(float fullWidth) {
    const float resting = privacyWidth(state);
    if (resting <= 0) return;
    layer = &scene.status;
    const Control control{ControlKind::Privacy};
    const float open = std::clamp(ui.hoverAmount(control), 0.0f, 1.1f);
    float width = resting;
    for (const BarState::InUse* use : {&state.microphone, &state.camera})
        if (use->shown) width += open * (use->width + 8);
    const float right = fullWidth - hubPill - pillGap - statusPillWidth() - pillGap - (state.recording ? recordingPill + pillGap : 0.0f);
    const Rect panel{whole(right - width), 0, width, barHeight};
    pill(panel, barHeight / 2, {ControlKind::Panel});
    // It does nothing when clicked; it only has to know that the pointer is there.
    const Rect chip = button(control, {panel.x + 4, itemTop, panel.width - 8, item}, theme::shapeFull, theme::tertiaryContainer, theme::onTertiaryContainer);
    float x = chip.x + 4;
    for (const auto& [use, glyph] : {std::pair{&state.microphone, state.microphone.muted ? "\U000F036D" : "\U000F036C"}, std::pair{&state.camera, "\U000F0567"}}) {
        if (!use->shown) continue;
        label({x, chip.y, privacySlot, chip.height}, glyph, icon(theme::onTertiaryContainer), 1.0f);
        x += privacySlot;
        // Once there is room for all of it: a name cut short while it opens would be drawn anew at every frame.
        const float strength = clamp01((open - 0.75f) * 4);
        if (strength > 0) label({x + 2, chip.y, use->width + 2, chip.height}, use->names, text(theme::weightText, theme::onTertiaryContainer), strength, true);
        x += open * (use->width + 8);
    }
}

// The tray and volume pill, and beside it the control centre's own pill. The
// first grows into the audio popup or an app's menu.
void Builder::status(float fullWidth) {
    layer = &scene.status;
    const float barWidth = fullWidth - hubPill - pillGap;  // where the tray pill ends
    const AudioState* audio = state.audio;
    const float closed = statusWidth(ui, state);
    const float audioSpring = ui.audioPopup();
    const float traySpring = ui.trayPopup();
    const float open = clamp01(audioSpring);
    const float menuOpen = clamp01(traySpring);
    const float controlOpen = clamp01(ui.hubOpen());  // only colours the hub button
    // The cards are made once: to know how far the panel grows, and then to be drawn in it.
    PopupCards cards(*this);
    Box sound, charge;
    if (audioSpring != 0) (sound = cards.volume()).fit(surfaceHeight);
    const float audioFull = barHeight + 4 + sound.height() + 8;
    const float menuFull = barHeight + 4 + ui.menuHeight() + 8;
    // Many tray icons can make the closed pill wider than a popup.
    const float audioRoom = std::max(audioWidth, closed) - closed;
    const float menuRoom = std::max(menuWidth, closed) - closed;
    // The battery popup grows from the same pill, out of the chip at its right end.
    const PowerState* power = state.power;
    const float powerSpring = power ? ui.powerPopup() : 0.0f;
    const float powerOpen = clamp01(powerSpring);
    if (powerSpring != 0) (charge = cards.battery(*power)).fit(surfaceHeight);
    const float powerFull = barHeight + 4 + charge.height() + 8;
    const float powerRoom = std::max(powerWidth, closed) - closed;
    const float width = closed + audioSpring * audioRoom + traySpring * menuRoom + powerSpring * powerRoom;
    const float height = barHeight + audioSpring * (audioFull - barHeight) +
                         traySpring * (menuFull - barHeight) + powerSpring * (powerFull - barHeight);
    const float panelX = whole(barWidth - width);
    const Rect panel{panelX, 0, barWidth - panelX, height};
    pill(panel, lerp(barHeight / 2, theme::shapeXl, clamp01(open + menuOpen + powerOpen)),
         {ControlKind::Panel});

    trayIcons(barWidth - closed + padding);
    const float batteryTake = power ? batteryChip + 4 : 0.0f;
    float x = barWidth - padding - batteryTake - volumeChip;

    // The volume button: filled while its popup is open, red while muted.
    const AudioDevice* output = audio ? audio->output() : nullptr;
    const bool muted = output && output->muted;
    const theme::Color closedColor =
        muted ? theme::errorContainer : theme::surfaceContainerHighest;
    const theme::Color closedContent = muted ? theme::onErrorContainer : theme::onSurface;
    const theme::Color openColor = muted ? theme::error : theme::primary;
    const theme::Color openContent = muted ? theme::onError : theme::onPrimary;
    const Control volumeControl{ControlKind::Volume};
    const float resting = lerp(full, theme::shapeSm, open);
    const Rect chip = button(volumeControl, {x, itemTop, volumeChip, item},
                             pressedRadius(volumeControl, resting, theme::shapeXs),
                             theme::mix(closedColor, openColor, open),
                             theme::mix(closedContent, openContent, open));
    // One of two fixed colours, so no text is redrawn mid-motion. A cross-fade
    // would leave it unreadable halfway.
    const theme::Color content = open < 0.5f ? closedContent : openContent;
    const float strength = output ? 1.0f : 0.5f;
    label({chip.x + 8, chip.y, 18, chip.height},
          volumeGlyph(output ? output->level : 0, !output || muted), icon(content), strength);
    label({chip.x + 28, chip.y, chip.width - 34, chip.height},
          output ? percentage(output->level) : "--", text(theme::weightText, content), strength);

    // The battery chip, last in the pill: filled while its popup is open, red when low.
    if (power) {
        using Status = PowerState::Status;
        // The machine's own battery, or else the lowest of the devices'.
        int shownPercent = power->percent;
        if (!power->available) {
            shownPercent = 100;
            for (const Peripheral& device : power->devices) shownPercent = std::min(shownPercent, device.percent);
        }
        const bool charging = power->available && power->status == Status::Charging;
        const bool low = power->available ? power->status == Status::Discharging && power->percent <= 15
                                          : shownPercent <= 15;
        const theme::Color batteryClosed = low ? theme::errorContainer : theme::surfaceContainerHighest;
        const theme::Color batteryInk = low ? theme::onErrorContainer : theme::onSurface;
        const theme::Color batteryOpen = low ? theme::error : theme::primary;
        const theme::Color batteryOpenInk = low ? theme::onError : theme::onPrimary;
        const Control control{ControlKind::Battery};
        const Rect pillChip = button(control, {barWidth - padding - batteryChip, itemTop, batteryChip, item},
                                     pressedRadius(control, lerp(full, theme::shapeSm, powerOpen), theme::shapeXs),
                                     theme::mix(batteryClosed, batteryOpen, powerOpen),
                                     theme::mix(batteryInk, batteryOpenInk, powerOpen));
        const theme::Color ink = powerOpen < 0.5f ? batteryInk : batteryOpenInk;
        label({pillChip.x + 8, pillChip.y, 18, pillChip.height}, batteryGlyph(shownPercent, charging), icon(ink));
        label({pillChip.x + 28, pillChip.y, pillChip.width - 34, pillChip.height},
              std::format("{}%", shownPercent), text(theme::weightText, ink));
    }

    // The control centre button, in a pill of its own.
    pill({fullWidth - hubPill, 0, hubPill, barHeight}, barHeight / 2, {ControlKind::Panel});
    const Control hubControl{ControlKind::Hub};
    const Rect hub = button(hubControl, {fullWidth - hubPill + padding, itemTop, item, item},
                            pressedRadius(hubControl, lerp(full, theme::shapeSm, controlOpen),
                                          theme::shapeXs),
                            theme::mix(theme::secondary, theme::primary, controlOpen),
                            theme::mix(theme::onSecondary, theme::onPrimary, controlOpen));
    // Two fixed colours, as with the volume button's text.
    label(hub, state.dnd ? theme::glyphBellOff : theme::glyphBell,
          icon(controlOpen < 0.5f ? theme::onSecondary : theme::onPrimary));
    // A dot for what is waiting, ringed in the pill's colour so it stays clear.
    if (state.unread > 0 && !state.dnd) {
        const Rect dot = place({fullWidth - hubPill + padding + item - 11, itemTop + 2, 10, 10});
        shapeOnScreen({dot.x - 2, dot.y - 2, dot.width + 4, dot.height + 4}, 7,
                      theme::surfaceContainer);
        shapeOnScreen(dot, 5, theme::error);
    }

    const Rect shown = place(panel);
    if (open > 0.01f || menuOpen > 0.01f || powerOpen > 0.01f)
        scene.popupPanels.push_back(shown);
    if (open > 0) {
        // The heading gives way when the tray icons need the whole row.
        if (audioRoom >= 70) {
            const float heading = clamp01((open - 0.6f) / 0.4f);
            label(place({panel.x + 20, itemTop, 60, item}), "Sound",
                  text(theme::weightBold, theme::onSurface, theme::textLg), heading, true);
        }
        cards.place(sound, shown, open);
        // The list of devices hangs from a button of a card, so that has to show first.
        const Rect& menu = ui.devices() == Interaction::Devices::Input ? cards.inputMenu : cards.outputMenu;
        const float list = clamp01(ui.deviceList()) * clamp01((open - 0.55f) / 0.35f);
        if (list > 0 && ui.devices() != Interaction::Devices::None && menu.width > 0) cards.deviceList(menu, list);
    }
    if (menuOpen > 0) {
        Box menu = cards.menu();
        menu.fit(surfaceHeight);
        cards.place(menu, shown, menuOpen);
    }
    if (powerOpen > 0 && power) {
        if (powerRoom >= 70) {
            const float heading = clamp01((powerOpen - 0.6f) / 0.4f);
            label(place({panel.x + 20, itemTop, 100, item}), "Battery",
                  text(theme::weightBold, theme::onSurface, theme::textLg), heading, true);
        }
        cards.place(charge, shown, powerOpen);
    }
    layer = nullptr;
}

// Each app's icon in a button of its own; `left` is where the row starts.
void Builder::trayIcons(float left) {
    float shown = 0;
    for (const TrayView& view : ui.tray()) shown += std::max(0.0f, view.present.value());
    float x = left + 6 * std::min(1.0f, shown);
    for (const TrayView& view : ui.tray()) {
        const float present = std::max(0.0f, view.present.value());
        if (present <= 0) continue;
        const Control control{ControlKind::TrayIcon, view.item.key};
        const bool listed = ui.menuItem() == view.item.key;
        const float lit = listed ? clamp01(ui.trayPopup()) : 0.0f;
        const Rect area = place({x - 4 * present, itemTop, traySlot * present, item});
        const Radii radius =
            pressedRadius(control, lerp(full, theme::shapeSm, lit), theme::shapeXs);
        const theme::Color color =
            theme::mix(theme::surfaceContainer, theme::secondaryContainer, lit);
        // An icon on its way out takes no clicks.
        if (view.present.target() > 0) {
            buttonOnScreen(control, area, radius, color, theme::onSurface);
        } else {
            shapeOnScreen(area, radius, color);
        }
        const float size = trayIcon * present;
        const Rect picture{area.x + (area.width - size) / 2, area.y + (area.height - size) / 2,
                           size, size};
        const float alpha = clamp01(present);
        if (view.item.icon) {
            layer->pictures.push_back({picture, 0, view.item.icon, alpha});
        } else {
            // No icon to show: the first letter of the app's name.
            shapeOnScreen(picture, theme::shapeFull, faded(theme::primaryContainer, alpha));
            label(picture, initial(view.item.title),
                  text(theme::weightBold, theme::onPrimaryContainer, 10), alpha);
        }
        x += traySlot * present;
    }
}

// The centre pill: clock on the left, player on the right. Either side opens a
// popup that the pill morphs into. For the calendar the clock chip expands into
// a card; for the player the cover grows large. The controls travel along.
void Builder::centre(float barWidth, float sideWidth) {
    constexpr float chipWidth = centreChip;
    constexpr float meterSlot = centreMeterSlot;
    constexpr float inset = 8;    // card to panel edge
    constexpr float rowPad = 14;  // player row to panel sides
    constexpr float transportWidth = 3 * item + 2 * spacing;

    // Without a player the calendar popup has no player row under it, and is as short as the month.
    const float withPlayer = clamp01(ui.mediaPresent());
    const float clockHeight = lerp(calendarBare, static_cast<float>(theme::clockPopupHeight), withPlayer);
    const float clockRow = clockHeight - rowBottom - item;  // the player row's top
    // The visualizer's share of the pill, which grows in when a player appears.
    const float presence = ui.visualizer();
    const float slot = meterSlot * presence;
    // A lyric line in the pill widens its title; the popups have no use for that.
    const float titleWidth = centreTitle + ui.lyricGrow() * clamp01(1 - ui.clockPopup() - ui.mediaPopup());
    // With no player the pill is just the date and time; the player part grows in with one.
    const float closedWidth = lerp(centreBare, centrePlain + (titleWidth - centreTitle) + slot, clamp01(ui.mediaPresent()));
    // The popups are never narrower than the pill they grow from.
    const float clockWidth = std::max(static_cast<float>(theme::clockPopupWidth), closedWidth);
    // The large clock fills what the calendar leaves, so a wider popup grows the clock, not a gap.
    const float cardWidth = clockWidth - inset - 8 - calendarWidth - inset;
    // Only where it clears the pills at either side of the bar.
    const PlayerPlaces plain = plainPlayer(), lyric = lyricPlayer(state.lyricsBig);
    const bool lyricsFit = (barWidth - lyric.width) / 2 >=
                           sideWidth + theme::pillGap;
    const float lyricsOpen = lyricsFit ? ui.lyrics() : 0.0f;
    const float mediaHeight = lerp(plain.height, lyric.height, lyricsOpen);
    const float mediaWidth = std::max(
        lerp(plain.width, lyric.width, lyricsOpen), closedWidth);

    // Skip it on screens too narrow to keep it clear of the side pills.
    const float widest = centreWidest;
    if ((barWidth - widest) / 2 < sideWidth + theme::pillGap) return;

    const float clock = ui.clockPopup();
    const float media = ui.mediaPopup();
    const float open = clamp01(clock + media);
    // Staged so the parts do not cross: the row leaves first, then spreads out
    // while the card grows into the space.
    // Both stop at 1: the spring's overshoot comes through the panel's size, so
    // the contents bounce with the panel and never further than it.
    const float spread = clamp01((clock - 0.2f) / 0.8f);
    const float grow = clamp01((clock - 0.3f) / 0.7f);
    const float toMedia = clamp01(media);

    const float width = closedWidth + clock * (clockWidth - closedWidth) +
                        media * (mediaWidth - closedWidth);
    const float height = barHeight + clock * (clockHeight - barHeight) +
                         media * (mediaHeight - barHeight);
    const Rect panel{whole((barWidth - width) / 2), 0, width, height};
    pill(panel, lerp(barHeight / 2, theme::shapeXl, open), {ControlKind::Panel});
    // The panel as it appears on screen.
    const Rect shown = place(panel);
    if (state.blurred && media > 0.01f) {
        // The cover, blurred, behind the player popup like the control centre's player.
        scene.backdrop = state.blurred;
        scene.backdropRect = shown;
        scene.backdropRadius = lerp(barHeight / 2, theme::shapeXl, open);
        scene.backdropOpacity = clamp01(media);
        scene.backdropShade = faded(state.tint ? state.tint->base : theme::surfaceContainer, 0.64f);
        scene.backdropAt = scene.shapes.size();
    }
    if (open > 0.01f) scene.popupPanels.push_back(shown);

    // Clock chip to card. Closed, it is round outside and tighter next to the
    // player; open, all corners follow the panel's. The player popup has no use
    // for it, so there it fades away. It stays at the bar's edge of the screen,
    // so a second click in the same place closes the popup again.
    const float chip = clamp01(1 - media * 2.5f);
    if (chip > 0) {
        const Rect card =
            place({lerp(panel.x + padding + centreDate, panel.x + inset, grow),
                   lerp(itemTop, inset, grow),
                   lerp(chipWidth, cardWidth, grow),
                   lerp(item, height - inset - lerp(inset, item + 2 * rowBottom, withPlayer), grow)});
        const float outer = lerp(full, theme::shapeXl - inset, grow);
        const float inner = lerp(theme::shapeSm, theme::shapeXl - inset, grow);
        const Radii radii{outer, inner, inner, outer};
        const theme::Color color = faded(theme::primaryContainer, chip);
        const Control control{ControlKind::Clock};
        if (media < 0.4f) {
            buttonOnScreen(control, card, radii, color, faded(theme::onPrimaryContainer, chip));
        } else {
            shapeOnScreen(card, radii, color);
        }

        // The small time stays until the card is tall enough for the large one.
        label(card, state.time, text(theme::weightBold, theme::onPrimaryContainer),
              clamp01((96 - card.height) / 16) * chip);
        // Only once the card is large enough to hold it.
        const float large = clamp01((card.height - 96) / 40) *
                            clamp01((card.width - 100) / 36) * chip;
        // Fixed widths keep these from being laid out again on every frame.
        const auto line = [&](float position, float lineHeight) {
            const float lineWidth = cardWidth - 8;
            return Rect{card.x + (card.width - lineWidth) / 2,
                        card.y + card.height * position - lineHeight / 2, lineWidth, lineHeight};
        };
        // With the weather under them, the time and the date move up to make room.
        const bool sky = state.weather.shown;
        label(line(sky ? 0.29f : 0.36f, 56), state.time,
              text(theme::weightBold, theme::onPrimaryContainer, theme::textDisplay), large);
        label(line(sky ? 0.51f : 0.60f, 22), state.weekday,
              text(theme::weightBold, theme::onPrimaryContainer, theme::textLg), large);
        label(line(sky ? 0.62f : 0.72f, 20), state.date,
              text(theme::weightText, theme::onPrimaryContainer), large);
        if (sky) {
            // A chip of its own: the picture, the temperature and the words.
            const TextStyle temperature = text(theme::weightBold, theme::onPrimaryContainer, theme::textLg);
            const TextStyle words = text(theme::weightText, theme::onPrimaryContainer, theme::textSm);
            const float chipWidth = std::min(card.width - 20, 140.0f);
            const Rect weather{card.x + (card.width - chipWidth) / 2, card.y + card.height * 0.84f - 18, chipWidth, 36};
            // A click opens the forecast in place of the month; the chip stays lit while it shows.
            const Control control{ControlKind::WeatherOpen};
            const theme::Color tone{theme::onPrimaryContainer.r, theme::onPrimaryContainer.g, theme::onPrimaryContainer.b,
                                    lerp(0.10f, 0.24f, ui.forecast())};
            if (large > 0.9f && media < 0.4f) {
                buttonOnScreen(control, weather, pressedRadius(control, 18, theme::shapeSm), faded(tone, large),
                               theme::onPrimaryContainer);
            } else {
                shapeOnScreen(weather, 18, faded(tone, large));
            }
            label({weather.x + 8, weather.y, 24, weather.height}, state.weather.glyph,
                  TextStyle{theme::fontIcon, 20, 400, theme::onPrimaryContainer, true}, large);
            label({weather.x + 36, weather.y + 2, weather.width - 44, 18}, state.weather.temperature, temperature, large,
                  true);
            label({weather.x + 36, weather.y + 18, weather.width - 44, 15}, state.weather.words, words, large * 0.85f,
                  true);
        }
    }

    // The date, to the left of the time. Clicking it opens the calendar too.
    const float dateShown = clamp01(1 - open * 4);
    if (dateShown > 0.01f) {
        const Rect box = place({panel.x + padding, itemTop, centreDate - 6, item});
        const Control control{ControlKind::Clock};
        if (dateShown > 0.9f) scene.hits.push_back({box, control});
        label(box, state.shortDate, text(theme::weightText, theme::onSurfaceVariant), dateShown);
    }

    // The player. Horizontal positions are relative to the panel: closed, in
    // the calendar popup and in the player popup.
    const auto across = [&](float closed, float inClock, float inMedia) {
        return whole(panel.x + closed + spread * (inClock - closed) + toMedia * (inMedia - closed));
    };
    // Vertical positions are worked out on screen. The calendar popup is
    // mirrored on a bottom bar, like the pill. The player popup is not: its
    // controls are along its bottom either way.
    const float closedY = place({0, itemTop, 0, item}).y;
    const float clockY = place({0, clockRow, 0, item}).y;
    const float mediaTop = state.atBottom ? surfaceHeight - mediaHeight : 0.0f;
    const auto down = [&](float inMedia) {
        return whole(closedY + clock * (clockY - closedY) + media * (inMedia - closedY));
    };
    const float rowY = down(mediaTop + mediaHeight - rowBottom - item);

    // The calendar rides in on the panel's right edge, so it never sticks out,
    // and fades in once there is room beside the card. On the way to the player
    // it leaves together with the card.
    const float calendarShown = clamp01((clock - 0.55f) / 0.35f) * chip;
    if (calendarShown > 0) {
        // The forecast takes the month's place while it is open.
        const float turned = state.weather.shown ? clamp01(ui.forecast()) : 0.0f;
        const float left = whole(panel.x + panel.width - inset - calendarWidth);
        // So does a day with its events.
        const float day = clamp01(ui.agenda());
        CalendarPages pages(*this, {shown, left, rowY, withPlayer});
        if (std::max(turned, day) < 0.99f) pages.month(calendarShown * clamp01(1 - std::max(turned, day) * 1.6f));
        if (day > 0.01f) pages.agenda(calendarShown * clamp01(day * 1.6f - 0.6f));
        if (turned > 0.01f) pages.forecast(calendarShown * clamp01(turned * 1.6f - 0.6f));
    }

    constexpr float coverClosed = padding + centreDate + chipWidth + 10;
    constexpr float titleClosed = coverClosed + item + 8;
    const float previousClosed = titleClosed + titleWidth + 12 + slot;
    const float previousClock = panel.width - rowPad - transportWidth;
    // With lyrics everything in the player popup has another place, which it goes to as they come.
    const float split = clamp01(lyricsOpen);
    PlayerPopup popup(*this, plain, lyric, split, shown, panel.x);
    // In the calendar popup the title follows the cover and the visualizer stands by the buttons.
    const float titleClock = rowPad + item + 12;
    const float titleRoomClock = previousClock - 12 - (slot > 0 ? meterWidth + 8 : 0.0f) - titleClock;

    // Cover art, or a music note while there is none.
    const MediaState& now = state.media;
    // With no player there is nothing to show: not in the pill, and not as a row in the calendar popup
    // either (only the player popup, if it was open when the player went away, keeps it).
    if (ui.mediaPresent() < 0.6f && media < 0.01f) return;
    const bool canOpen = now.available || ui.mediaOpen();
    const float coverSize = lerp(item, lerp(plain.cover.width, lyric.cover.width, lyricsOpen), media);
    const Rect cover{across(coverClosed, rowPad, plain.cover.x), down(mediaTop + plain.cover.y),
                     coverSize, coverSize};
    const float coverRadius = lerp(theme::shapeSm, theme::shapeLg, toMedia);
    const Control coverControl{ControlKind::Cover};
    // How strongly the cover reacts to the pointer.
    const float hint =
        canOpen ? clamp01(ui.hoverAmount(coverControl) + ui.pressAmount(coverControl)) : 0.0f;
    // Under an untouched picture the shape would only fringe its corners.
    if (canOpen && (!now.art || hint > 0)) {
        buttonOnScreen(coverControl, cover, coverRadius, theme::tertiaryContainer,
                       theme::onTertiaryContainer);
    } else {
        if (!now.art) shapeOnScreen(cover, coverRadius, theme::tertiaryContainer);
        if (canOpen) scene.hits.push_back({cover, coverControl});
    }
    if (now.art) {
        // Slightly see-through under the pointer, so the tint shows.
        scene.pictures.push_back({cover, coverRadius, now.art, 1 - 0.18f * hint});
    } else {
        label(cover, theme::glyphMusic, icon(theme::onTertiaryContainer), 1 - toMedia);
        label(cover, theme::glyphMusic,
              {theme::fontIcon, theme::iconXl, 400, theme::onTertiaryContainer, true}, toMedia);
    }

    const std::string title = now.available ? now.title : "Nothing playing";
    // The short title in the pill; the player popup has its own. Coming from
    // the calendar it has to be gone before it would cross the month.
    const float small = clamp01(1 - media * (3 + 6 * clamp01(clock)));
    if (small > 0) {
        const float rowTop = whole(closedY + clock * (clockY - closedY));
        const Rect box{across(titleClosed, titleClock, titleClosed), rowTop,
                       lerp(titleWidth, titleRoomClock, spread), item};
        // The text itself: centred in the pill, at the left in the calendar popup.
        const float wide = std::max(0.0f, state.titleWidth) + 2;
        const float textClosed = titleClosed + std::max(0.0f, (titleWidth - wide) / 2);
        const Rect textBox{across(textClosed, titleClock, textClosed), rowTop,
                           std::min(wide, lerp(titleWidth, titleRoomClock, spread)), item};
        if (canOpen && media < 0.3f) {
            const Control control{ControlKind::Title};
            buttonOnScreen(control, box, full, faded(theme::surfaceContainer, small),
                           faded(theme::onSurface, small));
        }
        TextStyle titleStyle = text(theme::weightText, now.available ? theme::onSurface : theme::onSurfaceVariant);
        std::string shownTitle = title;
        if (state.lyricsInBar) {
            // The line being sung stands in for the title, in the accent; sung words light up.
            const LyricView& line = state.lyrics.current;
            shownTitle = state.pillLyric;
            titleStyle.color = line.wordLit ? theme::onSurfaceVariant : theme::primary;
            if (line.wordLit) {
                titleStyle.litBytes = state.pillLit;
                titleStyle.litColor = theme::primary;
            }
        }
        label(textBox, shownTitle, titleStyle, small, true);
    }

    // The visualizer beside it. Its bars fan out as the pill makes room.
    const float room = clamp01(presence);
    if (state.levels && small > 0 && room > 0) {
        const float x = across(titleClosed + titleWidth + 8,
                               previousClock - 8 - meterWidth, titleClosed + titleWidth + 8);
        const Rect area{x, closedY + clock * (clockY - closedY) + (item - meterHeight) / 2,
                        meterWidth * room, meterHeight};
        meter(area, meterBar, meterHeight, small * room * room);
        // It opens the player popup like the title next to it.
        if (canOpen && media < 0.3f && room > 0.5f) {
            scene.hits.push_back(
                {{x - 8, area.y - (item - meterHeight) / 2, area.width + 8, item},
                 {ControlKind::Title}});
        }
    }

    // The rest of the player popup appears piece by piece, each once there is
    // room for it: the panel must be wide enough (coming from the calendar) and
    // tall enough (coming from the pill).
    const auto appear = [&](float from, float over, float tallFrom, float tallOver) {
        return clamp01((media - from) / over) * clamp01((height - tallFrom) / tallOver);
    };
    // Coming from the calendar on a bottom bar, the controls travel down past
    // the switcher, which waits until they are clear of it.
    const auto clearOf = [&](Rect PlayerPlaces::*part) {
        const Rect place = popup.between(part);
        return clamp01((rowY - (shown.y + place.y + place.height) + 6) / 16);
    };
    const PlayerPopup::Shown parts{.heading = appear(0.55f, 0.35f, 110, 50),
                                   .progress = appear(0.6f, 0.35f, 160, 30),
                                   .players = appear(0.7f, 0.3f, 168, 24) * clearOf(&PlayerPlaces::players) *
                                              clamp01(std::max(1 - 3 * split, 4 * split - 3)),  // it crosses the title on its way up
                                   .meter = appear(0.65f, 0.35f, 120, 40) * clearOf(&PlayerPlaces::meter) * room};
    // The pill may be wider than the popup, and on its way the panel is not yet as wide. Without lyrics the buttons keep to
    // its right edge.
    const float wider = (panel.width - plain.width) * (1 - split);
    if (media > 0.5f) popup.draw(parts, wider);
    if (media > 0.5f && lyricsOpen > 0.02f) popup.lyrics(parts.progress * clamp01((lyricsOpen - 0.55f) / 0.4f));

    // The buttons travel from the pill to the popup's bottom row, or with lyrics to a row of
    // their own under the cover, with shuffle and repeat beside them.
    // Not in the pill: there the buttons stay the size of the other items.
    const auto transport = [&](const Control& control, int slot, Rect PlayerPlaces::*part, bool enabled, float radius,
                               theme::Color color, theme::Color content, const char* glyph) {
        const float offset = slot * (item + spacing);
        const Rect place = popup.between(part);
        const float size = lerp(item, place.width, toMedia);
        const Rect rect{across(previousClosed + offset, previousClock + offset, place.x + wider),
                        down(mediaTop + place.y), size, size};
        if (enabled) {
            buttonOnScreen(control, rect, radius, color, content);
            label(rect, glyph, icon(content));
        } else {
            // Material's disabled look: faint container, fainter content.
            shapeOnScreen(rect, full,
                          theme::mix(theme::surfaceContainer, theme::onSurface, 0.12f));
            label(rect, glyph, icon(theme::onSurface), 0.38f);
        }
    };
    const Control previous{ControlKind::Previous}, play{ControlKind::Play},
        next{ControlKind::Next};
    transport(previous, 0, &PlayerPlaces::previous, now.canPrevious,
              pressedRadius(previous, full, theme::shapeSm), theme::surfaceContainerHighest,
              theme::onSurface, theme::glyphPrev);
    // Play is a toggle: round while paused, squarer while playing.
    const float playShape = lerp(full, theme::shapeSm, ui.playing());
    transport(play, 1, &PlayerPlaces::play, now.canToggle,
              pressedRadius(play, playShape, theme::shapeXs), theme::primary, theme::onPrimary,
              now.playing ? theme::glyphPause : theme::glyphPlay);
    transport(next, 2, &PlayerPlaces::next, now.canNext, pressedRadius(next, full, theme::shapeSm),
              theme::surfaceContainerHighest, theme::onSurface, theme::glyphNext);

    // Shuffle and repeat, only with lyrics, where there is room for them.
    const float extras = clamp01((lyricsOpen - 0.4f) / 0.5f) * parts.progress;
    if (extras > 0.01f && media > 0.5f) {
        const auto toggle = [&](const Control& control, const Rect& place, Rect PlayerPlaces::*beside, bool on, const char* glyph) {
            // As far from the button next to it as it will be, so that it comes along with that.
            const Rect there = popup.between(beside), last = lyric.*beside;
            const Rect rect{whole(panel.x + place.x + wider + (there.x + there.width / 2) - (last.x + last.width / 2)),
                            down(mediaTop + place.y + (there.y + there.height / 2) - (last.y + last.height / 2)), place.width, place.height};
            const theme::Color tint = on ? theme::primary : theme::onSurfaceVariant;
            const theme::Color none{0, 0, 0, 0};
            if (extras > 0.5f) {
                buttonOnScreen(control, rect, pressedRadius(control, full, theme::shapeSm), none,
                               tint);
            }
            label(rect, glyph, icon(tint), extras);
        };
        toggle({ControlKind::Shuffle}, lyric.shuffle, &PlayerPlaces::previous, now.shuffle, theme::glyphShuffle);
        toggle({ControlKind::Repeat}, lyric.repeat, &PlayerPlaces::next, now.repeat != 0,
               now.repeat == 2 ? theme::glyphRepeatOnce : theme::glyphRepeat);
    }
}

}  // namespace drawing

TextStyle pillTitleStyle() { return text(theme::weightText, theme::onSurface); }

TextStyle windowTitleStyle() { return text(theme::weightText, theme::onSurface); }

Scene layoutBar(float width, float height, const BarState& state, const Interaction& ui) {
    Builder builder{state, ui, height, {}};
    const float left = builder.workspaces();
    builder.window(width);
    builder.centre(width, std::max(left, statusWidth(ui, state) + hubPill + pillGap +
                                             (state.recording ? recordingPill + pillGap : 0.0f) +
                                             (privacyWidth(state) > 0 ? privacyWidth(state) + pillGap : 0.0f)));
    builder.recording(width);
    builder.privacy(width);
    builder.status(width);  // last, so its popup is on top
    return std::move(builder.scene);
}

TextStyle privacyStyle() { return text(theme::weightText, theme::onTertiaryContainer); }
