#include "scene.hpp"

#include "renderer.hpp"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ranges>
#include <utility>

#include "calendar.hpp"

namespace {

constexpr float barHeight = theme::barHeight;
constexpr float padding = theme::pillPadding;
constexpr float item = barHeight - 2 * padding;  // size of a round item in a pill
constexpr float itemTop = padding;
constexpr float full = item / 2;  // radius of a fully round item
constexpr float spacing = 4;
constexpr float switcherTop = 116;  // the player switcher, below the panel's top
// With lyrics the player popup grows: the left part a little wider and taller for a big cover and
// the controls, and the lyrics column to its right. All offsets are from the plain popup's.
// The cover is big on the left, the title, artist and album sit above the lyrics on the right,
// and one strip along the bottom holds the controls, visualizer and player switcher.
struct LyricsLayout {
    float grown;                                      // how much bigger the cover is than on a narrow monitor
    float textX = 264 + grown;                        // where the right-hand column starts
    float textWidth = lyricWidth(grown > 0);
    float extraWidth = textX + textWidth + 24 - theme::mediaPopupWidth;
    float extraHeight = 168 + grown;
    float extraCover = 100 + grown;                   // the cover is 232 then, or 292
    float stripTop = 256 + grown;                     // the bottom strip's top, under the cover
    float stripMid = 288 + grown;                     // the middle of the controls' row
    float buttons = grown / 2;                        // the controls stay centred under the cover
};
constexpr float lyricsRight = 16;         // right column to the popup's edge
constexpr float rowBottom = 12;      // under the open popups' bottom row
constexpr float calendarWidth = 256;
constexpr float calendarBare = 224;  // the calendar popup's height with no player under the month (6 week rows + padding)
// The visualizer in the pill and in the calendar popup.
constexpr float meterBar = 2;
constexpr float meterWidth = meterBar + (config::visualizerBars - 1) * 3.0f;
constexpr float meterHeight = 20;
// In the player popup, between the artist and the player switcher.
constexpr float largeBar = 7;
constexpr float largeTop = 70;  // below the panel's top
constexpr float largeHeight = 40;
// The right pill: tray icons, volume and the control centre button.
constexpr float trayIcon = 16;
constexpr float traySlot = trayIcon + 8;  // an icon's room, which takes clicks
constexpr float volumeChip = 76;
constexpr float hubPill = barHeight;  // the control centre's pill at the far right
constexpr float pillGap = 8;          // between it and the tray pill
// The tray menu popup.
constexpr float menuWidth = theme::trayMenuWidth;
constexpr float menuRow = theme::trayRow;
constexpr float menuSeparator = theme::traySeparator;
constexpr float menuHeader = theme::trayHeader;
constexpr float menuListMax = theme::trayListMax;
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
// The audio popup.
constexpr float audioWidth = theme::audioPopupWidth;
constexpr float cardInset = 8;  // card to panel edge
constexpr float cardHeight = theme::audioCardHeight;
constexpr float cardRadius = theme::shapeXl - cardInset;
constexpr float cardWidth = audioWidth - 2 * cardInset;  // once the popup is open
constexpr float listWidth = 280;
constexpr float listRow = 32;
constexpr int listRows = 6;  // at most

float lerp(float from, float to, float t) { return from + (to - from) * t; }
float clamp01(float t) { return std::clamp(t, 0.0f, 1.0f); }

TextStyle text(int weight, theme::Color color, float size = theme::textMd) {
    return {theme::fontText, size, weight, color};
}

TextStyle icon(theme::Color color) {
    return {theme::fontIcon, theme::iconMd, 400, color, true};
}

// The colour at a share of its opacity.
theme::Color faded(theme::Color color, float opacity) {
    color.a *= clamp01(opacity);
    return color;
}

// The audio popup's app card with room for a number of rows, which need not be
// whole while it grows. An empty list is a line of text.
float appsHeight(float rows) {
    const float body = rows < 1 ? lerp(theme::audioEmptyRow, theme::audioAppRow,
                                       std::max(0.0f, rows))
                                : rows * theme::audioAppRow;
    return theme::audioAppsFrame + body;
}

// Its three cards, top to bottom.
float cardStack(float rows) {
    return 2 * (cardHeight + theme::audioGap) + appsHeight(rows);
}

// A glyph for what BlueZ says a device is.
const char* bluetoothGlyph(const std::string& kind) {
    if (kind.starts_with("audio-headphones") || kind.starts_with("audio-headset"))
        return theme::glyphHeadphones;
    if (kind.starts_with("audio-")) return theme::glyphSpeaker;
    if (kind == "input-keyboard") return theme::glyphKeyboard;
    if (kind == "input-mouse" || kind == "input-tablet") return theme::glyphMouse;
    if (kind == "input-gaming") return theme::glyphGamepad;
    if (kind == "phone") return theme::glyphPhone;
    return theme::glyphBluetooth;
}

const char* volumeGlyph(float level, bool muted) {
    // Silent counts as muted, whichever way it got there.
    if (muted || level < 0.005f) return theme::glyphVolumeMute;
    if (level < 0.34f) return theme::glyphVolumeLow;
    return level < 0.67f ? theme::glyphVolumeMedium : theme::glyphVolumeHigh;
}

// The battery glyphs of the Material Design icons: outline when empty, then 10 to 90 and full.
std::string batteryGlyph(int percent, bool charging) {
    const auto encode = [](char32_t code) {
        std::string out;
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
        return out;
    };
    const int step = std::clamp(static_cast<int>(std::lround(percent / 10.0)), 0, 10);
    if (charging) return encode(0xF0084);
    return encode(step == 0 ? 0xF008E : 0xF0079 + static_cast<char32_t>(step >= 10 ? 0 : step));
}

// The battery pill left of the tray pill, which grows into the battery popup.
constexpr float batteryChip = 70;
constexpr float powerWidth = 300;
constexpr float powerCard = 118;
constexpr float deviceRow = 30;
constexpr std::size_t deviceRowsMax = 6;
float devicesHeight(const PowerState& p) {
    if (p.devices.empty()) return 0;
    return 34 + static_cast<float>(std::min(p.devices.size(), deviceRowsMax)) * deviceRow + 6;
}
float powerBodyHeight(const PowerState& p);
constexpr float powerProfiles = 92;
float powerBodyHeight(const PowerState& p) {
    float height = 0;
    const auto add = [&](float tall) {
        if (tall <= 0) return;
        if (height > 0) height += theme::audioGap;
        height += tall;
    };
    if (p.available) add(powerCard);
    add(devicesHeight(p));
    if (p.available && p.hasProfiles) add(powerProfiles);
    return height;
}

// The closed right pill: it widens with each tray icon.
float statusWidth(const Interaction& ui, const BarState& state) {
    float icons = 0;
    for (const TrayView& view : ui.tray()) icons += std::max(0.0f, view.present.value());
    // A little more room before the first icon than around the buttons.
    return 2 * padding + 6 * std::min(1.0f, icons) + icons * traySlot + volumeChip + (state.power ? batteryChip + 4 : 0.0f);
}

// The first bytes that make up one character.
std::string initial(const std::string& text) {
    if (text.empty()) return "?";
    std::size_t end = 1;
    while (end < text.size() && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) ++end;
    return text.substr(0, end);
}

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

float rowHeight(const TrayEntry& entry) { return entry.separator ? menuSeparator : menuRow; }

float rowsHeight(const std::vector<TrayEntry>& entries) {
    float height = 0;
    for (const TrayEntry& entry : entries) height += rowHeight(entry);
    return height;
}

std::string percentage(float level) { return std::format("{}%", percentOf(level)); }

// Seconds as 1:05 or 1:02:03.
std::string duration(double seconds) {
    const long total = static_cast<long>(std::max(0.0, seconds));
    return total >= 3600
               ? std::format("{}:{:02}:{:02}", total / 3600, total / 60 % 60, total % 60)
               : std::format("{}:{:02}", total / 60, total % 60);
}

// How visible each part of the player popup is.
struct Fades {
    float heading;   // title and artist
    float progress;  // progress bar and times
    float players;   // player switcher
    float meter;     // visualizer
};

// Collects one frame. Layout is written for a bar at the top of the screen;
// for a bottom bar every rectangle is mirrored, so popups grow upwards.
TextStyle iconSized(theme::Color color, float size);
// The height of a romanized line under a lyric line: its rows and a little space above them.
constexpr float romanGap = 5;
constexpr float romanRoom(int rows, float row) { return rows > 0 ? static_cast<float>(rows) * row + romanGap : 0.0f; }

struct Builder {
    const BarState& state;
    const Interaction& ui;
    float surfaceHeight;
    Scene scene;
    Layer* layer = nullptr;  // where to draw; nullptr is the bottom one
    LyricsLayout lyricsAt{state.lyricsBig ? 60.0f : 0.0f};

    std::vector<Shape>& shapes() { return layer ? layer->shapes : scene.shapes; }
    std::vector<Wave>& waves() { return layer ? layer->waves : scene.waves; }
    std::vector<Label>& labels() { return layer ? layer->labels : scene.labels; }

    Rect place(Rect rect) const {
        if (state.atBottom) rect.y = surfaceHeight - rect.y - rect.height;
        return rect;
    }

    Rect shape(const Rect& rect, const Radii& radii, theme::Color color) {
        const Rect placed = place(rect);
        shapes().push_back({placed, radii, color});
        return placed;
    }

    void label(const Rect& placed, std::string content, const TextStyle& style,
               float opacity = 1.0f, bool alignLeft = false) {
        labels().push_back({placed, std::move(content), style, opacity, alignLeft});
    }

    void pill(const Rect& rect, const Radii& radii, const Control& control = {}) {
        const Rect placed = shape(rect, radii, theme::surfaceContainer);
        scene.pills.push_back(placed);
        if (control.kind != ControlKind::None) scene.hits.push_back({placed, control});
    }

    // Like shape(), for a rectangle already in screen coordinates.
    void shapeOnScreen(const Rect& rect, const Radii& radii, theme::Color color) {
        shapes().push_back({rect, radii, color});
    }

    // An interactive shape: tinted with its content colour on hover and press
    // (a Material state layer).
    void buttonOnScreen(const Control& control, const Rect& rect, const Radii& radii,
                        theme::Color color, theme::Color content) {
        const float tint = clamp01(theme::hoverLayer * ui.hoverAmount(control) +
                                   theme::pressLayer * ui.pressAmount(control));
        // A see-through button (the title) shows only the tint.
        theme::Color blended = theme::mix(color, content, tint);
        blended.a = color.a;
        shapeOnScreen(rect, radii, blended);
        scene.hits.push_back({rect, control});
    }

    Rect button(const Control& control, const Rect& rect, const Radii& radii, theme::Color color,
                theme::Color content) {
        const Rect placed = place(rect);
        buttonOnScreen(control, placed, radii, color, content);
        return placed;
    }

    // Round buttons turn squarer while pressed.
    float pressedRadius(const Control& control, float resting, float pressed) const {
        return std::max(0.0f, lerp(resting, pressed, ui.pressAmount(control)));
    }

    float workspaceEdge = 0;  // right edge of the workspace pill as drawn

    float workspaces();
    void window(float barWidth);
    void status(float barWidth);
    void recording(float fullWidth);
    void privacy(float fullWidth);
    float statusPillWidth() const;
    void powerCards(const Rect& shown, float open, const PowerState& power);
    void trayIcons(float left);
    void trayMenu(const Rect& shown, float open);
    void menuEntry(const TrayEntry& entry, const Rect& row, bool leading, float alpha);
    void audioCards(const Rect& shown, float open);
    void deviceCard(const Rect& card, AudioTarget::Kind kind, float alpha, Rect& button);
    void appsCard(const Rect& card, float alpha);
    void deviceList(const Rect& button, float opacity);
    void muteButton(const Control& control, const Rect& rect, bool muted, const char* glyph,
                    bool enabled, float alpha);
    void slider(const Rect& area, float level, bool muted, const Control& control,
                theme::Color active, theme::Color rest, float thickness, float alpha,
                bool enabled);
    void centre(float barWidth, float sideWidth);
    void month(const Rect& shown, float left, float rowY, float opacity, float withPlayer);
    void agenda(const Rect& shown, float left, float rowY, float opacity, float withPlayer);
    void forecast(const Rect& shown, float left, float rowY, float opacity, float withPlayer);
    void player(const Rect& shown, float left, float transportX, float rowY, const Fades& fades,
                float lyricsOpen);
    void lyricColumn(const Rect& shown, float left, float bottom, float opacity);
    void progress(const Rect& area, float fraction, bool known, bool seekable, float opacity,
                  theme::Color accent = theme::primary,
                  theme::Color rest = theme::secondaryContainer);
    void meter(const Rect& area, float barWidth, float height, float opacity);
};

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
        const Rect rect{x, (barHeight - tall) / 2, width, tall};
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

    const float x = workspaceEdge > 0 ? workspaceEdge + theme::pillGap : 0;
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

// The red pill with the recording time, left of the tray pill. A click stops the recording.
constexpr float recordingPill = 96;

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
    const Rect panel{right - recordingPill, 0, recordingPill, barHeight};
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

// The mark for a microphone or camera in use, left of the others. Pointing at it makes room for the names.
constexpr float privacySlot = 26;

float privacyWidth(const BarState& state) {
    const int marks = (state.microphone.shown ? 1 : 0) + (state.camera.shown ? 1 : 0);
    return marks == 0 ? 0.0f : 8 + 8 + static_cast<float>(marks) * privacySlot;
}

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
    const Rect panel{right - width, 0, width, barHeight};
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
    const float audioFull = barHeight + 4 + cardStack(ui.appRows()) + 8;
    const float menuFull = barHeight + 4 + ui.menuHeight() + 8;
    // Many tray icons can make the closed pill wider than a popup.
    const float audioRoom = std::max(audioWidth, closed) - closed;
    const float menuRoom = std::max(menuWidth, closed) - closed;
    // The battery popup grows from the same pill, out of the chip at its right end.
    const PowerState* power = state.power;
    const float powerSpring = power ? ui.powerPopup() : 0.0f;
    const float powerOpen = clamp01(powerSpring);
    const float powerBody = power ? powerBodyHeight(*power) : 0.0f;
    const float powerFull = barHeight + 4 + powerBody + 8;
    const float powerRoom = std::max(powerWidth, closed) - closed;
    const float width = closed + audioSpring * audioRoom + traySpring * menuRoom + powerSpring * powerRoom;
    const float height = barHeight + audioSpring * (audioFull - barHeight) +
                         traySpring * (menuFull - barHeight) + powerSpring * (powerFull - barHeight);
    const Rect panel{barWidth - width, 0, width, height};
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
        audioCards(shown, open);
    }
    if (menuOpen > 0) trayMenu(shown, menuOpen);
    if (powerOpen > 0 && power) {
        if (powerRoom >= 70) {
            const float heading = clamp01((powerOpen - 0.6f) / 0.4f);
            label(place({panel.x + 20, itemTop, 100, item}), "Battery",
                  text(theme::weightBold, theme::onSurface, theme::textLg), heading, true);
        }
        powerCards(shown, powerOpen, *power);
    }
    layer = nullptr;
}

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

// The centre pill: clock on the left, player on the right. Either side opens a
// popup that the pill morphs into. For the calendar the clock chip expands into
// a card; for the player the cover grows large. The controls travel along.
void Builder::centre(float barWidth, float sideWidth) {
    constexpr float chipWidth = centreChip;
    constexpr float meterSlot = centreMeterSlot;
    constexpr float inset = 8;    // card to panel edge
    constexpr float rowPad = 14;  // player row to panel sides
    constexpr float bigCover = 132;
    constexpr float transportWidth = 3 * item + 2 * spacing;
    constexpr float mediaPad = 12;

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
    const bool lyricsFit = (barWidth - theme::mediaPopupWidth - lyricsAt.extraWidth) / 2 >=
                           sideWidth + theme::pillGap;
    const float lyricsOpen = lyricsFit ? ui.lyrics() : 0.0f;
    const float mediaHeight = theme::mediaPopupHeight + lyricsOpen * lyricsAt.extraHeight;
    const float mediaRow = mediaHeight - rowBottom - item;
    const float mediaWidth = std::max(
        static_cast<float>(theme::mediaPopupWidth) + lyricsOpen * lyricsAt.extraWidth, closedWidth);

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
    const Rect panel{(barWidth - width) / 2, 0, width, height};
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
        return panel.x + closed + spread * (inClock - closed) + toMedia * (inMedia - closed);
    };
    // Vertical positions are worked out on screen. The calendar popup is
    // mirrored on a bottom bar, like the pill. The player popup is not: its
    // controls are along its bottom either way.
    const float closedY = place({0, itemTop, 0, item}).y;
    const float clockY = place({0, clockRow, 0, item}).y;
    const float mediaTop = state.atBottom ? surfaceHeight - mediaHeight : 0.0f;
    const auto down = [&](float inMedia) {
        return closedY + clock * (clockY - closedY) + media * (inMedia - closedY);
    };
    const float rowY = down(mediaTop + mediaRow);

    // The calendar rides in on the panel's right edge, so it never sticks out,
    // and fades in once there is room beside the card. On the way to the player
    // it leaves together with the card.
    const float calendarShown = clamp01((clock - 0.55f) / 0.35f) * chip;
    if (calendarShown > 0) {
        // The forecast takes the month's place while it is open.
        const float turned = state.weather.shown ? clamp01(ui.forecast()) : 0.0f;
        const float left = panel.x + panel.width - inset - calendarWidth;
        // So does a day with its events.
        const float day = clamp01(ui.agenda());
        if (std::max(turned, day) < 0.99f) month(shown, left, rowY, calendarShown * clamp01(1 - std::max(turned, day) * 1.6f), withPlayer);
        if (day > 0.01f) agenda(shown, left, rowY, calendarShown * clamp01(day * 1.6f - 0.6f), withPlayer);
        if (turned > 0.01f) forecast(shown, left, rowY, calendarShown * clamp01(turned * 1.6f - 0.6f), withPlayer);
    }

    constexpr float coverClosed = padding + centreDate + chipWidth + 10;
    constexpr float titleClosed = coverClosed + item + 8;
    const float previousClosed = titleClosed + titleWidth + 12 + slot;
    const float previousClock = panel.width - rowPad - transportWidth;
    const float previousMedia = panel.width - mediaPad - transportWidth;
    // In the calendar popup the title follows the cover and the visualizer stands by the buttons.
    const float titleClock = rowPad + item + 12;
    const float titleRoomClock = previousClock - 12 - (slot > 0 ? meterWidth + 8 : 0.0f) - titleClock;

    // Cover art, or a music note while there is none.
    const MediaState& now = state.media;
    // With no player there is nothing to show: not in the pill, and not as a row in the calendar popup
    // either (only the player popup, if it was open when the player went away, keeps it).
    if (ui.mediaPresent() < 0.6f && media < 0.01f) return;
    const bool canOpen = now.available || ui.mediaOpen();
    const float coverExtra = lyricsOpen * lyricsAt.extraCover;
    const float coverSize = lerp(item, bigCover + coverExtra, media);
    const Rect cover{across(coverClosed, rowPad, mediaPad), down(mediaTop + mediaPad),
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
        const float rowTop = closedY + clock * (clockY - closedY);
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
    const float clearance =
        rowY - (shown.y + lerp(switcherTop, 12, clamp01(lyricsOpen)) + item);
    const float meterClearance =
        rowY - (shown.y + lerp(largeTop, lyricsAt.stripMid - largeHeight / 2, clamp01(lyricsOpen)) + largeHeight);
    const Fades fades{.heading = appear(0.55f, 0.35f, 110, 50),
                      .progress = appear(0.6f, 0.35f, 160, 30),
                      .players = appear(0.7f, 0.3f, 168, 24) * clamp01((clearance + 6) / 16),
                      .meter = appear(0.65f, 0.35f, 120, 40) *
                               clamp01((meterClearance + 6) / 16) * room};
    // The progress bar stays at the panel's bottom edge.
    const float progressY = shown.y + shown.height - rowBottom - item;
    if (media > 0.5f) player(shown, panel.x, previousMedia, progressY, fades, lyricsOpen);
    if (media > 0.5f && lyricsOpen > 0.02f) {
        lyricColumn(shown, panel.x, progressY,
                    fades.progress * clamp01((lyricsOpen - 0.35f) / 0.5f));
    }

    // The buttons travel from the pill to the popup's bottom row, or with lyrics to a row of
    // their own under the cover, with shuffle and repeat beside them.
    // Not in the pill: there the buttons stay the size of the other items.
    const float split = clamp01(lyricsOpen);
    const float grown = split * clamp01(toMedia);
    const auto transport = [&](const Control& control, int slot, float bandX, float bandSize,
                               bool enabled, float radius, theme::Color color,
                               theme::Color content, const char* glyph) {
        const float offset = slot * (item + spacing);
        const float size = lerp(item, bandSize, grown);
        const float inMedia = lerp(previousMedia + offset, bandX, split);
        const Rect rect{across(previousClosed + offset, previousClock + offset, inMedia),
                        lerp(rowY, down(mediaTop + lyricsAt.stripMid - size / 2), split), size, size};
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
    transport(previous, 0, 54 + lyricsAt.buttons, 40, now.canPrevious,
              pressedRadius(previous, full, theme::shapeSm), theme::surfaceContainerHighest,
              theme::onSurface, theme::glyphPrev);
    // Play is a toggle: round while paused, squarer while playing.
    const float playShape = lerp(full, theme::shapeSm, ui.playing());
    transport(play, 1, 104 + lyricsAt.buttons, 48, now.canToggle,
              pressedRadius(play, playShape, theme::shapeXs), theme::primary, theme::onPrimary,
              now.playing ? theme::glyphPause : theme::glyphPlay);
    transport(next, 2, 162 + lyricsAt.buttons, 40, now.canNext, pressedRadius(next, full, theme::shapeSm),
              theme::surfaceContainerHighest, theme::onSurface, theme::glyphNext);

    // Shuffle and repeat, only with lyrics, where there is room for them.
    const float extras = clamp01((lyricsOpen - 0.4f) / 0.5f) * fades.progress;
    if (extras > 0.01f && media > 0.5f) {
        const auto toggle = [&](const Control& control, float bandX, bool on, const char* glyph) {
            constexpr float size = 32;
            const Rect rect{panel.x + bandX, down(mediaTop + lyricsAt.stripMid - size / 2), size, size};
            const theme::Color tint = on ? theme::primary : theme::onSurfaceVariant;
            const theme::Color none{0, 0, 0, 0};
            if (extras > 0.5f) {
                buttonOnScreen(control, rect, pressedRadius(control, full, theme::shapeSm), none,
                               tint);
            }
            label(rect, glyph, icon(tint), extras);
        };
        toggle({ControlKind::Shuffle}, 12 + lyricsAt.buttons, now.shuffle, theme::glyphShuffle);
        toggle({ControlKind::Repeat}, 212 + lyricsAt.buttons, now.repeat != 0,
               now.repeat == 2 ? theme::glyphRepeatOnce : theme::glyphRepeat);
    }
}

// The calendar popup's month: a header with navigation, then week numbers and
// days in a grid. `shown` is the panel on screen, `rowY` the player row's top.
void Builder::month(const Rect& shown, float left, float rowY, float opacity, float withPlayer) {
    constexpr float width = calendarWidth;
    constexpr float column = width / 8;  // week numbers and seven days
    constexpr float header = 8;          // tops, below the panel's top
    constexpr float names = 40;
    constexpr float grid = 60;
    constexpr float rowHeight = 26;
    constexpr float mark = 24;  // the circle behind today
    constexpr float bottom = grid + 6 * rowHeight;

    const calendar::Month shownMonth = calendar::month(state.today, ui.monthOffset());
    // Like the card, it stays by the panel's edge away from the player row: the
    // top, or on a bottom bar the bottom.
    const float top = state.atBottom ? surfaceHeight - bottom - header : shown.y;
    // Each part appears once the player row has moved clear of it.
    const auto visible = [&](float from, float tall) {
        const float room = state.atBottom
                               ? top + from - (rowY + item)
                               : shown.height - (rowBottom + item) * withPlayer - (from + tall);
        // With no player row there is nothing to clear.
        return opacity * clamp01((room + (1 - withPlayer) * 1000 + 8) / 16);
    };
    // A newly chosen month slides in from the side and fades up.
    const float slide = ui.monthSlide();
    const float shift = 8 * slide;  // within the panel's padding
    const float arrived = 1 - clamp01(std::abs(slide));

    if (opacity > 0.5f) {
        scene.hits.push_back(
            {{left, top + header, width, bottom - header}, {ControlKind::Calendar}});
    }

    label({left + 4 + shift, top + header, 132, item}, shownMonth.title,
          text(theme::weightBold, theme::onSurface, theme::textLg),
          visible(header, item) * arrived, true);

    const auto roundButton = [&](const Control& control, const Rect& rect, float resting,
                                 theme::Color color, theme::Color content) {
        const float alpha = visible(header, item);
        const float radius = pressedRadius(control, resting, theme::shapeSm);
        if (alpha > 0.5f) {
            buttonOnScreen(control, rect, radius, faded(color, alpha), content);
        } else {
            shapeOnScreen(rect, radius, faded(color, alpha));
        }
        return alpha;
    };
    const auto arrow = [&](ControlKind kind, float x, const char* glyph) {
        const Rect rect{x, top + header, item, item};
        const float alpha = roundButton({kind}, rect, full, theme::surfaceContainerHighest,
                                        theme::onSurface);
        label(rect, glyph, icon(theme::onSurface), alpha);
    };
    arrow(ControlKind::MonthPrevious, left + width - 2 * item - spacing,
          theme::glyphChevronLeft);
    arrow(ControlKind::MonthNext, left + width - item, theme::glyphChevronRight);
    // The way back, only needed when looking elsewhere.
    if (ui.monthOffset() != 0) {
        const Rect rect{left + width - 2 * item - spacing - 56, top + header + 2, 52, item - 4};
        const float alpha = roundButton({ControlKind::MonthToday}, rect, (item - 4) / 2,
                                        theme::secondaryContainer, theme::onSecondaryContainer);
        label(rect, "Today",
              text(theme::weightBold, theme::onSecondaryContainer, theme::textSm), alpha);
    }

    static constexpr const char* dayNames[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    for (int day = 0; day < 7; ++day) {
        const theme::Color color = day < 5 ? theme::onSurfaceVariant : theme::secondary;
        label({left + (day + 1) * column, top + names, column, 18}, dayNames[day],
              text(theme::weightBold, color, theme::textSm), visible(names, 18));
    }

    // Week numbers sit on a tonal strip, which grows with the rows.
    float stripTop = top + grid;
    float stripEnd = top + bottom;
    if (state.atBottom) {
        stripTop = std::max(stripTop, rowY + item);
    } else {
        stripEnd = std::min(stripEnd, shown.y + shown.height - rowBottom - item);
    }
    if (stripEnd - stripTop > mark) {
        shapeOnScreen({left + (column - mark) / 2, stripTop, mark, stripEnd - stripTop}, mark / 2,
                      faded(theme::surfaceContainerHigh, opacity));
    }

    for (int row = 0; row < 6; ++row) {
        const calendar::Week& week = shownMonth.weeks[row];
        const float y = grid + row * rowHeight;
        const float alpha = visible(y, rowHeight);
        if (alpha <= 0) continue;
        label({left, top + y, column, rowHeight}, std::to_string(week.number),
              text(week.current ? theme::weightBold : theme::weightText,
                   week.current ? theme::primary : theme::outline, theme::textSm),
              alpha * arrived);

        for (int day = 0; day < 7; ++day) {
            const calendar::Day& cell = week.days[day];
            const Rect box{left + (day + 1) * column + shift, top + y, column, rowHeight};
            const Control control{ControlKind::CalendarDay, std::to_string(cell.date.time_since_epoch().count())};
            // Not while the popup still opens: on a bottom bar the second click of a double one would land on a day.
            if (alpha * arrived > 0.5f && ui.clockPopup() > 0.97f) scene.hits.push_back({box, control});
            if (const float tint = clamp01(theme::hoverLayer * 1.5f * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control)); tint > 0.004f && !cell.today)
                shapeOnScreen({box.x + (column - mark) / 2, box.y + (rowHeight - mark) / 2, mark, mark}, mark / 2, faded(theme::onSurface, tint * alpha * arrived));
            if (cell.today) {
                shapeOnScreen({box.x + (column - mark) / 2, box.y + (rowHeight - mark) / 2, mark,
                               mark},
                              mark / 2,
                              faded(cell.inMonth ? theme::primary : theme::primaryContainer,
                                    alpha * arrived));
            }
            const theme::Color color =
                !cell.today ? theme::onSurface
                : cell.inMonth ? theme::onPrimary
                               : theme::onPrimaryContainer;
            const float dim = cell.inMonth || cell.today ? 1.0f : 0.32f;
            label(box, std::to_string(cell.number),
                  text(cell.today ? theme::weightBold : theme::weightText, color),
                  alpha * arrived * dim);
            // A dot for each calendar with something on that day.
            const auto at = static_cast<std::size_t>(row * 7 + day);
            if (state.marks && at < state.marks->size()) {
                const std::vector<int>& marks = (*state.marks)[at];
                constexpr float dot = 3.5f, apart = 1.5f;
                float x = box.x + (column - static_cast<float>(marks.size()) * (dot + apart) + apart) / 2;
                for (const int source : marks) {
                    shapeOnScreen({x, box.y + rowHeight - 6, dot, dot}, dot / 2, faded(cell.today ? color : calendarColour(source), alpha * arrived * dim));
                    x += dot + apart;
                }
            }
        }
    }
}

// A day's events in the calendar popup. It keeps to the month's box, like the forecast.
void Builder::agenda(const Rect& shown, float left, float rowY, float opacity, float withPlayer) {
    constexpr float width = calendarWidth, header = 8, bottom = 60 + 6 * 26;
    constexpr float rowTop = 50, rowHeight = 40, gap = 2;
    if (opacity <= 0.001f) return;
    const float top = state.atBottom ? surfaceHeight - bottom - header : shown.y;
    const auto visible = [&](float from, float tall) {
        const float room = state.atBottom ? top + from - (rowY + item)
                                          : shown.height - (rowBottom + item) * withPlayer - (from + tall);
        return opacity * clamp01((room + (1 - withPlayer) * 1000 + 8) / 16);
    };
    const AgendaView& day = state.agenda;
    if (opacity > 0.5f) scene.hits.push_back({{left, top + header, width, bottom - header}, {ControlKind::Calendar}});
    const float headerAlpha = visible(header, item);
    const auto round = [&](ControlKind kind, float x, const char* glyph, theme::Color fill, theme::Color content) {
        const Control control{kind};
        const Rect rect{x, top + header, item, item};
        if (headerAlpha > 0.5f) buttonOnScreen(control, rect, pressedRadius(control, full, theme::shapeSm), faded(fill, headerAlpha), content);
        else shapeOnScreen(rect, full, faded(fill, headerAlpha));
        label(rect, glyph, icon(content), headerAlpha);
    };
    round(ControlKind::AgendaBack, left, theme::glyphChevronLeft, theme::surfaceContainerHighest, theme::onSurface);
    round(ControlKind::AgendaAdd, left + width - item, "\U000F0415", theme::secondaryContainer, theme::onSecondaryContainer);
    label({left + item + 10, top + header, width - 2 * item - 16, item}, day.title, text(theme::weightBold, theme::onSurface, theme::textLg), headerAlpha, true);

    const int all = static_cast<int>(day.rows.size());
    if (all == 0) {
        label({left, top + 92, width, 28}, "\U000F00F2", TextStyle{theme::fontIcon, 26, 400, theme::outline, true}, visible(92, 28));
        label({left, top + 126, width, 20}, "Nothing planned", text(theme::weightText, theme::onSurfaceVariant), visible(126, 20));
        return;
    }
    scene.hiddenEvents = std::max(0, all - agendaRows);
    const int first = std::clamp(ui.agendaScroll(), 0, scene.hiddenEvents);
    const float room = width - (scene.hiddenEvents ? 8 : 0);
    for (int i = 0; i < agendaRows && first + i < all; ++i) {
        const AgendaView::Row& event = day.rows[static_cast<std::size_t>(first + i)];
        const float y = rowTop + static_cast<float>(i) * (rowHeight + gap);
        const float alpha = visible(y, rowHeight);
        if (alpha <= 0.001f) continue;
        const Rect row{left, top + y, room, rowHeight};
        shapeOnScreen(row, theme::shapeSm, faded(theme::surfaceContainerHigh, alpha));
        shapeOnScreen({row.x + 6, row.y + 7, 4, rowHeight - 14}, 2, faded(calendarColour(event.source), alpha));
        const bool asked = event.own && ui.agendaAsked() == event.uid;
        const float button = asked ? 64 : 26;
        const float words = room - 18 - (event.own ? button + 8 : 8);
        label({row.x + 18, row.y + 3, words, 18}, event.title, text(theme::weightBold, theme::onSurface), alpha, true);
        label({row.x + 18, row.y + 20, words, 16}, event.about, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
        if (!event.own) continue;
        const Control control{ControlKind::AgendaRemove, event.uid};
        const Rect rect{row.x + room - button - 6, row.y + 7, button, 26};
        const theme::Color fill = asked ? theme::errorContainer : theme::surfaceContainerHigh;
        const theme::Color content = asked ? theme::onErrorContainer : theme::onSurfaceVariant;
        if (alpha > 0.5f) buttonOnScreen(control, rect, 13, faded(fill, alpha), content);
        else shapeOnScreen(rect, 13, faded(fill, alpha));
        if (asked) label(rect, "Delete?", text(theme::weightBold, content, theme::textSm), alpha);
        else label(rect, "\U000F01B4", TextStyle{theme::fontIcon, 14, 400, content, true}, alpha);
    }
    if (scene.hiddenEvents) {
        const float tall = agendaRows * (rowHeight + gap) - gap;
        const float thumb = tall * agendaRows / static_cast<float>(all);
        const float at = (tall - thumb) * static_cast<float>(first) / static_cast<float>(scene.hiddenEvents);
        shapeOnScreen({left + width - 4, top + rowTop + at, 4, thumb}, 2, faded(theme::outline, visible(rowTop, tall)));
    }
}

// The forecast in the calendar popup: the days, each with its high and low on a shared scale, or one
// day's hours. It keeps to the month's box, so the popup does not change size.
void Builder::forecast(const Rect& shown, float left, float rowY, float opacity, float withPlayer) {
    constexpr float width = calendarWidth;
    constexpr float header = 8;
    constexpr float bottom = 60 + 6 * 26;  // as tall as the month
    const WeatherView& sky = state.weather;
    if (sky.days.empty() || opacity <= 0.001f) return;
    const float top = state.atBottom ? surfaceHeight - bottom - header : shown.y;
    const auto visible = [&](float from, float tall) {
        const float room = state.atBottom ? top + from - (rowY + item)
                                          : shown.height - (rowBottom + item) * withPlayer - (from + tall);
        return opacity * clamp01((room + (1 - withPlayer) * 1000 + 8) / 16);
    };
    const float slide = ui.daySlide();
    const float shift = 10 * slide;
    const float arrived = 1 - clamp01(std::abs(slide));
    const int chosen = std::clamp(ui.forecastDay(), -1, static_cast<int>(sky.days.size()) - 1);

    if (opacity > 0.5f) scene.hits.push_back({{left, top + header, width, bottom - header}, {ControlKind::Calendar}});

    // The way back, and what is shown.
    const Control back{ControlKind::WeatherBack};
    const Rect backRect{left, top + header, item, item};
    const float headerAlpha = visible(header, item);
    if (headerAlpha > 0.5f) {
        buttonOnScreen(back, backRect, pressedRadius(back, full, theme::shapeSm),
                       faded(theme::surfaceContainerHighest, headerAlpha), theme::onSurface);
    } else {
        shapeOnScreen(backRect, full, faded(theme::surfaceContainerHighest, headerAlpha));
    }
    label(backRect, theme::glyphChevronLeft, icon(theme::onSurface), headerAlpha);
    const std::string title = chosen < 0 ? (sky.place.empty() ? std::string("Forecast") : sky.place)
                                         : sky.days[static_cast<std::size_t>(chosen)].date;
    label({left + item + 10 + shift, top + header, width - item - 10, item}, title,
          text(theme::weightBold, theme::onSurface, theme::textLg), headerAlpha * arrived, true);

    if (chosen < 0) {
        // One row a day: the name, the picture, the chance of rain, and the low and high either
        // side of a bar placed on the week's own scale.
        constexpr float rowTop = 52, rowHeight = 27;
        const float span = std::max(1.0f, sky.warmest - sky.coldest);
        constexpr float barLeft = 150, barWidth = 52;
        for (std::size_t i = 0; i < sky.days.size(); ++i) {
            const WeatherView::Day& day = sky.days[i];
            const float y = rowTop + static_cast<float>(i) * rowHeight;
            const float alpha = visible(y, rowHeight) * arrived;
            if (alpha <= 0.001f) continue;
            const Rect row{left + shift, top + y, width, rowHeight - 1};
            const Control control{ControlKind::WeatherDay, std::to_string(i)};
            const float tint = clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control));
            if (tint > 0.01f) shapeOnScreen(row, row.height / 2, faded(theme::onSurface, tint * alpha));
            if (alpha > 0.5f) scene.hits.push_back({row, control});
            label({row.x + 10, row.y, 50, row.height}, day.name,
                  text(i == 0 ? theme::weightBold : theme::weightText, theme::onSurface, theme::textMd), alpha, true);
            label({row.x + 58, row.y, 24, row.height}, day.glyph, TextStyle{theme::fontIcon, 17, 400, theme::primary, true},
                  alpha);
            label({row.x + 86, row.y, 34, row.height}, day.rain, text(theme::weightBold, theme::tnCyan, theme::textSm),
                  alpha, true);
            label({row.x + 112, row.y, 34, row.height}, day.low, text(theme::weightText, theme::onSurfaceVariant, theme::textSm),
                  alpha, false);
            const Rect track{row.x + barLeft, row.y + row.height / 2 - 2.5f, barWidth, 5};
            shapeOnScreen(track, 2.5f, faded(theme::surfaceContainerHighest, alpha));
            const float from = (day.lowValue - sky.coldest) / span, to = (day.highValue - sky.coldest) / span;
            const Rect fill{track.x + from * barWidth, track.y, std::max(5.0f, (to - from) * barWidth), 5};
            shapeOnScreen(fill, 2.5f, faded(theme::primary, alpha));
            label({row.x + barLeft + barWidth + 4, row.y, 40, row.height}, day.high,
                  text(theme::weightBold, theme::onSurface, theme::textSm), alpha, false);
        }
        return;
    }

    // One day: its hours, every third one, in two rows of four.
    const WeatherView::Day& day = sky.days[static_cast<std::size_t>(chosen)];
    if (day.hours.empty()) {
        label({left, top + 60, width, 40}, chosen == 0 ? "No hours left today" : "No hourly forecast yet", text(theme::weightText, theme::onSurfaceVariant),
              visible(60, 40) * arrived);
        return;
    }
    constexpr float tileWidth = 60, tileHeight = 76, gap = (width - 4 * tileWidth) / 3;
    for (std::size_t i = 0; i < day.hours.size() && i < 8; ++i) {
        const WeatherView::Hour& hour = day.hours[i];
        const float y = 54 + static_cast<float>(i / 4) * (tileHeight + 6);
        const float alpha = visible(y, tileHeight) * arrived;
        if (alpha <= 0.001f) continue;
        const Rect tile{left + shift + static_cast<float>(i % 4) * (tileWidth + gap), top + y, tileWidth, tileHeight};
        shapeOnScreen(tile, theme::shapeMd, faded(theme::surfaceContainerHigh, alpha));
        label({tile.x, tile.y + 6, tile.width, 15}, hour.time, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
        label({tile.x, tile.y + 22, tile.width, 22}, hour.glyph, TextStyle{theme::fontIcon, 19, 400, theme::primary, true}, alpha);
        label({tile.x, tile.y + 44, tile.width, 18}, hour.temperature, text(theme::weightBold, theme::onSurface, theme::textMd), alpha);
        if (!hour.rain.empty())
            label({tile.x, tile.y + 60, tile.width, 13}, hour.rain, text(theme::weightBold, theme::tnCyan, 11), alpha);
    }
}

// The player popup's own contents: title, artist, the player switcher and the
// progress bar. `shown` is the panel on screen.
void Builder::player(const Rect& shown, float left, float transportX, float rowY,
                     const Fades& fades, float lyricsOpen) {
    const float split = clamp01(lyricsOpen);
    const float column = lerp(160, lyricsAt.textX, split);  // where the text starts
    // The text keeps one width per layout, so it is not laid out again while the popup grows.
    const float headerWidth = split > 0.5f
        ? theme::mediaPopupWidth + lyricsAt.extraWidth - lyricsAt.textX - lyricsRight
        : theme::mediaPopupWidth - 160 - 12;
    const MediaState& now = state.media;
    const float x = left + column;
    const float titleY = shown.y + lerp(18, 50, split);
    const float bylineY = shown.y + lerp(44, 76, split);

    label({x, titleY, headerWidth, 24}, now.available ? now.title : "Nothing playing",
          text(theme::weightBold, theme::onSurface, theme::textLg), fades.heading, true);
    const TextStyle byline = text(theme::weightText, theme::onSurfaceVariant);
    if (!now.available) {
        label({x, bylineY, headerWidth, 20}, "Start a song to see it here", byline, fades.heading,
              true);
    } else {
        std::string joined = now.artist;
        if (!now.album.empty()) joined += (joined.empty() ? "" : "  \u2022  ") + now.album;
        label({x, bylineY, headerWidth, 20}, joined, byline, fades.heading, true);
    }
    // Where the switcher and the visualizer go: stacked in the plain popup; with lyrics the
    // switcher is above the title and the visualizer runs along the bottom strip.
    const float fullWidth = theme::mediaPopupWidth + lyricsAt.extraWidth - lyricsAt.textX - lyricsRight;
    const float chipsX = lerp(160, lyricsAt.textX, split);
    const float chipsWidth = lerp(theme::mediaPopupWidth - 160 - 12, fullWidth, split);
    const float chipsY = lerp(switcherTop, 12, split);
    const float chipsHeight = lerp(item, 32, split);
    const float meterX = lerp(160, lyricsAt.textX, split);
    const float vizWidth = lerp(theme::mediaPopupWidth - 160 - 12, fullWidth, split);
    const float meterY = lerp(largeTop, lyricsAt.stripMid - largeHeight / 2, split);

    // Player switcher: a connected button group, the selected one fully round.
    std::vector<const MediaState::Player*> players;
    for (const MediaState::Player& player : now.players) players.push_back(&player);
    constexpr std::size_t shownPlayers = 3;
    if (players.size() > shownPlayers) {
        const auto chosen = std::ranges::find_if(
            players, [](const MediaState::Player* p) { return p->selected; });
        // The selected one is always among those shown.
        if (chosen != players.end() && chosen - players.begin() >= std::ptrdiff_t{shownPlayers})
            players[shownPlayers - 1] = *chosen;
        players.resize(shownPlayers);
    }
    constexpr float gap = 2;
    const int count = static_cast<int>(players.size());
    const float chipWidth =
        (chipsWidth - (std::max(count, 2) - 1) * gap) / std::max(count, 2);
    for (int i = 0; i < count; ++i) {
        const MediaState::Player& player = *players[i];
        const Control control{ControlKind::Player, player.id};
        const Rect rect{left + chipsX + i * (chipWidth + gap), shown.y + chipsY, chipWidth, chipsHeight};
        const theme::Color color = player.selected ? theme::secondaryContainer
                                                   : theme::surfaceContainerHighest;
        const theme::Color content =
            player.selected ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        const float inner = player.selected ? full : theme::shapeSm;
        const float startRadius =
            pressedRadius(control, i == 0 ? full : inner, theme::shapeXs);
        const float endRadius =
            pressedRadius(control, i == count - 1 ? full : inner, theme::shapeXs);
        const Radii radii{startRadius, endRadius, endRadius, startRadius};
        if (fades.players > 0.5f) {
            buttonOnScreen(control, rect, radii, faded(color, fades.players), content);
        } else {
            shapeOnScreen(rect, radii, faded(color, fades.players));
        }
        label({rect.x + 8, rect.y, rect.width - 16, rect.height}, player.name,
              text(theme::weightBold, content, theme::textSm), fades.players);
    }

    // Progress: elapsed time, the bar and the length, left of the controls.
    constexpr float timeWidth = 48;
    const float barLeft = left + 60;
    // With lyrics the buttons sit above the bar, which then runs the popup's whole width.
    const float barRight =
        lerp(left + transportX - 56,
             left + theme::mediaPopupWidth + split * lyricsAt.extraWidth - 60, split);
    const bool seekable = now.canSeek && fades.progress > 0.5f;
    const std::optional<float> scrub = now.canSeek ? state.scrub : std::nullopt;
    const float fraction =
        scrub ? *scrub
              : (now.length > 0 ? clamp01(static_cast<float>(now.position / now.length)) : 0.0f);

    const TextStyle timeStyle = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
    if (now.available) {
        label({barLeft - 4 - timeWidth, rowY, timeWidth, item},
              duration(scrub ? *scrub * now.length : now.position), timeStyle, fades.progress);
    }
    if (now.length > 0) {
        label({barRight + 4, rowY, timeWidth, item}, duration(now.length), timeStyle,
              fades.progress);
    }
    progress({barLeft, rowY, barRight - barLeft, item}, fraction, now.length > 0, seekable,
             fades.progress);

    // The visualizer grows in from its middle line.
    if (state.levels && fades.meter > 0) {
        meter({left + meterX, shown.y + meterY, vizWidth, largeHeight}, largeBar,
              largeHeight * fades.meter, fades.meter);
    }
}

// The lyrics beside the player in the popup: the line being sung large and bright, the
// others smaller and fading with their distance from it. The list glides so that the
// sung line stays a little above the middle; the wheel moves it by hand for a while.
void Builder::lyricColumn(const Rect& shown, float left, float bottom, float opacity) {
    const LyricList& list = state.lyrics;
    if (!list.lines || list.lines->text.empty() || !state.lyricRows ||
        state.lyricRows->size() != list.lines->text.size() || opacity <= 0.0f)
        return;
    constexpr float smallRow = 24, bigRow = 31;  // a wrapped row's height at 18 and 24 px
    constexpr float romanSmallRow = 18, romanBigRow = 20;
    constexpr float pad = 16;                    // above and below a line together
    const LyricLines& lines = *list.lines;
    const auto count = static_cast<int>(lines.text.size());
    const float areaTop = shown.y + 100;  // below the title, artist and album
    const Rect area{left + lyricsAt.textX, areaTop, lyricsAt.textWidth,
                    std::min(bottom - 8, shown.y + lyricsAt.stripTop - 12) - areaTop};
    if (area.height < 40) return;

    const bool synced = lines.synced;
    const float position = synced ? ui.lyricPosition() : 0.0f;
    // Heights grow smoothly into the big size as the position reaches a line.
    std::vector<float> top(static_cast<std::size_t>(count) + 1, 0.0f), tall(count);
    for (int i = 0; i < count; ++i) {
        const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
        const float small = static_cast<float>(rows.small) * smallRow + romanRoom(rows.romanSmall, romanSmallRow) + pad;
        const float big = static_cast<float>(rows.large) * bigRow + romanRoom(rows.romanLarge, romanBigRow) + pad;
        const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
        tall[static_cast<std::size_t>(i)] = small + near * (big - small);
        top[static_cast<std::size_t>(i) + 1] = top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)];
    }
    const float total = top[static_cast<std::size_t>(count)];
    const float furthest = std::max(0.0f, total - area.height);
    // The middle of the line between the two the position is at, put at 40% of the height.
    const float at = std::clamp(position, 0.0f, static_cast<float>(count - 1));
    const int first = static_cast<int>(std::floor(at));
    const int second = std::min(first + 1, count - 1);
    const float mix = at - static_cast<float>(first);
    const auto middle = [&](int i) {
        return top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)] / 2;
    };
    // A line too tall for that starts at the top instead of above it.
    const auto start = [&](int i) { return std::min(middle(i) - area.height * 0.4f, top[static_cast<std::size_t>(i)]); };
    const float sung = synced ? std::clamp(lerp(start(first), start(second), mix), 0.0f, furthest)
                              : 0.0f;
    scene.lyricLeast = -sung;
    scene.lyricMost = furthest - sung;
    const float offset = std::clamp(sung + ui.lyricScroll(), 0.0f, furthest);

    const float away = clamp01(std::abs(ui.lyricScroll()) / 40);
    const bool seekable = synced && state.media.canSeek && state.media.length > 0;
    scene.hits.push_back({area, {ControlKind::LyricList}});
    const int nearest = synced ? static_cast<int>(std::lround(position)) : -1;
    for (int i = 0; i < count; ++i) {
        const float y = area.y + top[static_cast<std::size_t>(i)] - offset;
        const float height = tall[static_cast<std::size_t>(i)];
        if (y + height < area.y - 6 || y > area.y + area.height + 6) continue;
        const bool big = i == nearest;
        const float centre = y + height / 2;
        const Control control = seekable ? Control{ControlKind::LyricLine, std::to_string(i)}
                                         : Control{ControlKind::LyricList};
        const float hover = seekable ? clamp01(ui.hoverAmount(control)) : 0.0f;
        float base = 0.8f;
        if (synced) {
            const float distance = static_cast<float>(std::abs(i - nearest));
            base = big ? 1.0f : std::max(0.15f, 0.55f - 0.15f * (distance - 1));
            base = lerp(base, std::max(base, 0.65f), away);  // scrolled by hand: to be read
            if (!big) base = lerp(base, std::max(base, 0.85f), hover);
        }
        // Lines at the edges fade out instead of being cut.
        const float edge = clamp01((centre - area.y) / 48) *
                           clamp01((area.y + area.height - centre) / 48);
        const float alpha = opacity * base * edge;
        if (alpha > 0.01f) {
            const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
            TextStyle style = lyricStyle(big);
            style.maxLines = std::max(1, big ? rows.large : rows.small);
            // Its share of the height, as that glides between the two sizes.
            const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
            const float romanTall = lerp(romanRoom(rows.romanSmall, romanSmallRow),
                                         romanRoom(rows.romanLarge, romanBigRow), near);
            if (romanTall > 0) {
                TextStyle under = lyricRomanStyle(big);
                under.maxLines = big ? rows.romanLarge : rows.romanSmall;
                if (big && i == list.index && list.current.wordLit) {
                    under.litBytes = list.current.romanLitBytes;
                    under.litColor = theme::primary;
                }
                label({area.x, y + height - pad / 2 - romanTall + romanGap, area.width, romanTall - romanGap}, lines.roman[static_cast<std::size_t>(i)], under, alpha, true);
            }
            std::string content = lines.text[static_cast<std::size_t>(i)];
            if (big) {
                style.color = list.current.wordLit ? theme::onSurfaceVariant : theme::primary;
                if (i == list.index && list.current.wordLit && list.current.text == content) {
                    style.litBytes = list.current.litBytes;
                    style.litColor = theme::primary;
                }
            }
            label({area.x, y + pad / 2, area.width, height - pad - romanTall}, std::move(content), style,
                  alpha, true);
        }
        if (seekable) {
            const float from = std::max(y, area.y), to = std::min(y + height, area.y + area.height);
            if (to > from) scene.hits.push_back({{area.x, from, area.width, to - from}, control});
        }
    }
    // Scrolled away from the song: a button takes them back at once.
    if (synced && away > 0.01f) {
        const Control control{ControlKind::LyricSync};
        const Rect pill{area.x + area.width - 104, area.y + area.height - 36, 104, 36};
        const float alpha = opacity * away;
        const theme::Color fill = theme::mix(theme::primaryContainer, theme::onPrimaryContainer,
                                             clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control)));
        layer = &scene.top;  // over the lines
        shapeOnScreen(pill, pressedRadius(control, 18, theme::shapeMd), faded(fill, alpha));
        if (ui.lyricsScrolled()) scene.hits.push_back({pill, control});
        label({pill.x + 8, pill.y, 28, pill.height}, "\U000F04E6", iconSized(theme::onPrimaryContainer, 18), alpha);
        label({pill.x + 40, pill.y, pill.width - 48, pill.height}, "Resync",
              text(theme::weightBold, theme::onPrimaryContainer, theme::textMd), alpha, true);
        layer = nullptr;
    }
}

// Visualizer bars spread over an area, growing both ways from its middle. They
// shrink to dots when the music stops. `height` is that of a full bar.
void Builder::meter(const Rect& area, float barWidth, float height, float opacity) {
    constexpr int count = config::visualizerBars;
    const float step = (area.width - barWidth) / (count - 1);
    const float playing = clamp01(ui.playing());
    const float middle = area.y + area.height / 2;
    for (int i = 0; i < count; ++i) {
        const float level = (*state.levels)[i] * playing;
        const float tall = barWidth + level * std::max(0.0f, height - barWidth);
        // Bass sits in the middle in cava's stereo layout: blue there, shading
        // to purple at both ends.
        const float outward = std::abs(2.0f * i / (count - 1) - 1);
        shapeOnScreen({area.x + i * step, middle - tall / 2, barWidth, tall}, barWidth / 2,
                      faded(theme::mix(theme::primary, theme::secondary, outward), opacity));
    }
    scene.meters.push_back(area);
}

// A Material 3 Expressive slider: a thick track split by a thin handle.
void Builder::progress(const Rect& area, float fraction, bool known, bool seekable,
                       float opacity, theme::Color accent, theme::Color rest) {
    constexpr float thickness = 8;
    constexpr float handle = theme::sliderHandle;
    constexpr float handleHeight = 22;
    constexpr float gap = 4;  // between the handle and the track

    const Control control{ControlKind::Seek};
    if (seekable) scene.hits.push_back({area, control});

    const float y = area.y + (area.height - thickness) / 2;
    // Inner ends are squarer than outer ones.
    const auto segment = [&](float from, float to, bool startsOuter, bool endsOuter,
                             theme::Color color) {
        if (to - from < 1) return;
        const float start = startsOuter ? thickness / 2 : 2;
        const float end = endsOuter ? thickness / 2 : 2;
        shapeOnScreen({from, y, to - from, thickness}, {start, end, end, start},
                      faded(color, opacity));
    };

    const float centre = area.x + handle / 2 + fraction * (area.width - handle);
    if (!known) {
        segment(area.x, area.x + area.width, true, true, theme::surfaceContainerHighest);
        return;
    }
    // Without a handle the two parts simply meet with a small gap.
    const float clearance = seekable ? handle / 2 + gap : gap / 2;
    segment(area.x, centre - clearance, true, false, accent);
    segment(centre + clearance, area.x + area.width, false, true, rest);
    if (!seekable) return;

    // The handle narrows while held and grows a little under the pointer.
    const bool held = ui.scrubbing();
    const float thin = held ? 2.0f : handle;
    const float tall = handleHeight + 4 * clamp01(ui.hoverAmount(control));
    shapeOnScreen({centre - thin / 2, area.y + (area.height - tall) / 2, thin, tall}, thin / 2,
                  faded(accent, opacity));
}

// ---- The control centre -------------------------------------------------

constexpr float hubMargin = 14;
constexpr float hubGap = 10;
constexpr float hubInner = hubPanelWidth - 2 * hubMargin;
constexpr float hubBanner = 68;
constexpr float hubRow = 60;
constexpr float hubTile = 68;
constexpr float systemHeight = 96;  // the system card
constexpr float hubShift = 40;  // how far a page slides while it changes
constexpr float hubDeviceRow = 60;
constexpr float hubDevicePitch = 66;

constexpr const char* glyphAccount = "\U000F0009";
constexpr const char* glyphLock = "\U000F033E";
constexpr const char* glyphImage = "\U000F02E9";
constexpr const char* glyphPower = "\U000F0425";
constexpr const char* glyphLogout = "\U000F0343";
constexpr const char* glyphRestart = "\U000F0709";
constexpr const char* glyphCable = "\U000F0200";
constexpr const char* glyphVpn = "\U000F0582";
constexpr const char* glyphDrive = "\U000F129E";
constexpr const char* glyphEject = "\U000F01EA";
constexpr const char* glyphOpenFolder = "\U000F0770";
constexpr const char* glyphBrightness = "\U000F00DF";
constexpr const char* glyphWifi = "\U000F05A9";
constexpr const char* glyphBell = "\U000F009A";
constexpr const char* glyphBellOff = "\U000F009B";
constexpr const char* glyphNight = "\U000F0594";
constexpr const char* glyphScan = "\U000F0349";
constexpr const char* glyphWifiOff = "\U000F05AA";
constexpr const char* glyphRefresh = "\U000F0450";
constexpr const char* glyphEye = "\U000F06D0";
constexpr const char* glyphEyeOff = "\U000F06D1";

// The signal strength as an icon; a lock marks a network that wants a password.
const char* wifiGlyph(int strength, bool locked) {
    if (strength >= 75) return locked ? "\U000F0929" : "\U000F0928";
    if (strength >= 50) return locked ? "\U000F0926" : "\U000F0925";
    if (strength >= 25) return locked ? "\U000F0923" : "\U000F0922";
    return locked ? "\U000F0920" : "\U000F091F";
}
constexpr const char* glyphClose = "\U000F0156";
constexpr const char* glyphChevronDown = "\U000F0140";
constexpr const char* glyphChevronRight = "\U000F0142";

// A notification card.
constexpr float notePad = 12;
constexpr float noteIcon = 40;
constexpr float noteTextX = notePad + noteIcon + 10;
constexpr float noteLine = 16;
constexpr float noteGap = 8;
constexpr float noteActions = 30;
constexpr float noteGroup = 30;
constexpr int noteTitleSize = theme::textMd;
constexpr float noteBodySize = theme::textSm;

TextStyle iconSized(theme::Color color, float size) {
    return {theme::fontIcon, size, 400, color, true};
}

struct HubBuilder {
    const HubState& hub;
    BarState dummy;
    Builder b;
    float originX;
    float originY = 8;
    float height;  // of the panel itself

    HubBuilder(const HubState& state, const Interaction& ui, float surfaceHeight)
        : hub(state),
          dummy(makeDummy(state)),
          b{dummy, ui, surfaceHeight, {}},
          originX(lerp(hubSurfaceWidth, 12, state.slide)),
          height(surfaceHeight - 16) {}

    static BarState makeDummy(const HubState& state) {
        BarState bar;
        // The panel runs the height of the screen, so it is never mirrored; only
        // the surface's margins follow the bar's edge.
        bar.atBottom = false;
        bar.audio = state.audio;
        return bar;
    }

    // A rectangle given in the panel's coordinates, as it lies on the surface.
    Rect at(float x, float y, float w, float h, float dx = 0) const {
        return b.place({originX + x + dx, originY + y, w, h});
    }

    void shape(const Rect& r, const Radii& radii, theme::Color color) {
        b.shapeOnScreen(r, radii, color);
    }
    void label(const Rect& r, const std::string& content, const TextStyle& style, float alpha,
               bool left = false) {
        b.label(r, content, style, alpha, left);
    }
    // A button; it takes input only once its page is mostly there.
    void button(const Control& control, const Rect& r, const Radii& radii, theme::Color color,
                theme::Color content, float alpha) {
        if (alpha > 0.5f) {
            b.buttonOnScreen(control, r, radii, faded(color, alpha), content);
        } else {
            shape(r, radii, faded(color, alpha));
        }
    }
    void layerTo(Layer* layer) { b.layer = layer; }

    void build();
    void banner(float y, float alpha, float dx);
    void levelRow(float y, bool volume, float alpha, float dx);
    void tile(const Rect& r, const char* id, const char* glyph, const std::string& title,
              const std::string& status, float on, bool enabled, float alpha);
    float playerCard(float y, float alpha, float dx);
    void notifications(float y, float alpha, float dx);
    void systemCard(float y, float alpha, float dx);
    void silencedList(float top, float alpha, float dx);
    float noteCard(float y, const NotificationView& note, bool toast, bool interactive,
                   bool muted, float alpha, float dx);
    void toastStack(const ToastState& toasts);
    void mainPage(float alpha, float dx);
    float drivesCard(float y, float alpha, float dx);
    void bluetoothPage(float alpha, float dx);
    void wifiPage(float alpha, float dx);
    float phoneCard(float y, float alpha, float dx);
    void phonePage(float alpha, float dx);
    void linkRow(const Rect& rect, const LinksState::Link& link, float alpha);
    void powerMenu();
};

void HubBuilder::build() {
    if (hub.slide <= 0.001f) return;
    const Rect panel = at(0, 0, hubPanelWidth, height);
    // The panel with a thin outline.
    shape({panel.x - 1, panel.y - 1, panel.width + 2, panel.height + 2}, theme::shapeXxl + 1,
          theme::outlineVariant);
    shape(panel, theme::shapeXxl, theme::surface);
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

// The banner: who is logged in, how long for, and lock and power.
void HubBuilder::banner(float y, float alpha, float dx) {
    shape(at(hubMargin, y, hubInner, hubBanner, dx), theme::shapeXl,
          faded(theme::surfaceContainerHigh, alpha));
    const Rect avatar = at(hubMargin + 14, y + 13, 42, 42, dx);
    shape(avatar, 21, faded(theme::primaryContainer, alpha));
    label(avatar, glyphAccount, iconSized(theme::onPrimaryContainer, 24), alpha);

    const float right = hubMargin + hubInner;
    const Control powerControl{ControlKind::HubPower}, lockControl{ControlKind::HubLock};
    const float powerOpen = clamp01(hub.power);
    const Rect powerRect = at(right - 14 - 40, y + 14, 40, 40, dx);
    const Rect lockRect = at(right - 14 - 40 - 8 - 40, y + 14, 40, 40, dx);
    button(lockControl, lockRect, b.pressedRadius(lockControl, 20, theme::shapeSm),
           theme::surfaceContainerHighest, theme::onSurfaceVariant, alpha);
    label(lockRect, glyphLock, iconSized(theme::onSurfaceVariant, 18), alpha);
    const Control wallpaperControl{ControlKind::HubWallpaper};
    const Rect wallpaperRect = at(right - 14 - 40 - 8 - 40 - 8 - 40, y + 14, 40, 40, dx);
    button(wallpaperControl, wallpaperRect,
           b.pressedRadius(wallpaperControl, 20, theme::shapeSm), theme::surfaceContainerHighest,
           theme::onSurfaceVariant, alpha);
    label(wallpaperRect, glyphImage, iconSized(theme::onSurfaceVariant, 18), alpha);
    const Control settingsControl{ControlKind::HubSettings};
    const Rect settingsRect = at(right - 14 - 40 - 3 * 48, y + 14, 40, 40, dx);
    button(settingsControl, settingsRect, b.pressedRadius(settingsControl, 20, theme::shapeSm), theme::surfaceContainerHighest,
           theme::onSurfaceVariant, alpha);
    label(settingsRect, "\U000F0493", iconSized(theme::onSurfaceVariant, 18), alpha);
    button(powerControl, powerRect,
           b.pressedRadius(powerControl, lerp(20, theme::shapeMd, powerOpen), theme::shapeSm),
           theme::mix(theme::surfaceContainerHighest, theme::errorContainer, powerOpen),
           powerOpen > 0.5f ? theme::onErrorContainer : theme::onSurfaceVariant, alpha);
    label(powerRect, glyphPower,
          iconSized(powerOpen > 0.5f ? theme::onErrorContainer : theme::onSurfaceVariant, 18),
          alpha);

    const float textX = hubMargin + 14 + 42 + 12;
    const float textWidth = (right - 14 - 40 - 3 * 48 - 8) - textX;
    label(at(textX, y + 14, textWidth, 22, dx), hub.user,
          text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);
    label(at(textX, y + 36, textWidth, 18, dx), hub.uptime,
          text(theme::weightText, theme::onSurfaceVariant), alpha, true);
}

// The volume row (with a mute button) or the brightness row.
void HubBuilder::levelRow(float y, bool volume, float alpha, float dx) {
    shape(at(hubMargin, y, hubInner, hubRow, dx), theme::shapeXl,
          faded(theme::surfaceContainerHigh, alpha));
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
    const Rect area = at(hubMargin + 60, y + 12, hubInner - 60 - 54, 36, dx);
    b.slider(area, level, muted, slider, theme::primary, theme::surfaceContainerHighest, 16,
             alpha, !volume || output != nullptr);
    label(at(hubMargin + hubInner - 14 - 40, y, 40, hubRow, dx),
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
    const float radius = b.pressedRadius(control, lerp(theme::shapeLg, theme::shapeXl, t),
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
    const bool chips = now.players.size() > 1;
    const float cardHeight = 16 + (chips ? 28 + 14 : 0) + 84 + 14 + 36 + 14 + 56 + 16;
    const Rect card = at(hubMargin, y, hubInner, cardHeight, dx);
    const theme::Color accent = hub.tint ? hub.tint->accent : theme::primary;
    const theme::Color onAccent = hub.tint ? hub.tint->base : theme::onPrimary;
    const theme::Color shade = hub.tint ? hub.tint->base : theme::surfaceContainerHigh;

    shape(card, theme::shapeXl, faded(theme::surfaceContainerHigh, alpha));
    // The blurred cover is a picture; pictures come after a layer's shapes, so
    // it gets a layer of its own and what lies over it another.
    layerTo(&b.scene.status);
    if (hub.blurred) b.scene.status.pictures.push_back({card, theme::shapeXl, hub.blurred, alpha, true});
    layerTo(&b.scene.deviceList);
    shape(card, theme::shapeXl, faded(shade, (hub.blurred ? 0.62f : 0.0f) * alpha));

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
    // A box that ends at the bar's end, with the text centred in it.
    label(at(left + width - 70, row + 20, 70, 16, dx), known ? duration(now.length) : "--:--",
          small, alpha);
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

int bodyLinesShown(const NotificationView& note, bool toast) {
    return std::min(note.bodyLines, toast ? 3 : 2);
}

float noteHeight(const NotificationView& note, bool toast, bool interactive) {
    const int lines = bodyLinesShown(note, toast);
    const bool buttons = interactive && !note.actions.empty();
    return std::max(notePad * 2 + noteIcon,
                    notePad + 40 + (lines ? 2 + lines * noteLine : 0) +
                        (buttons ? 8 + noteActions : 0) + notePad);
}

}  // namespace

NotificationView viewOf(const Notification& note, const Renderer& renderer) {
    NotificationView view;
    view.id = note.id;
    view.app = note.app;
    view.summary = note.summary;
    view.body = note.body;
    view.icon = note.icon;
    view.urgency = note.urgency;
    TextStyle body = text(theme::weightText, theme::onSurfaceVariant, noteBodySize);
    view.bodyLines = renderer.textLines(note.body, body, hubInner - noteTextX - notePad);
    view.clickable = note.hasDefault();
    for (const auto& action : note.actions) {
        if (action.first != "default") view.actions.push_back(action);
    }
    const std::time_t when = std::chrono::system_clock::to_time_t(note.time);
    std::tm local{};
    localtime_r(&when, &local);
    view.time = std::format("{:02}:{:02}", local.tm_hour, local.tm_min);
    return view;
}

namespace {

// One notification: its picture, who sent it and when, the title, the text
// that fits and the app's buttons. Returns its height.
float HubBuilder::noteCard(float y, const NotificationView& note, bool toast, bool interactive,
                           bool muted, float alpha, float dx) {
    const float height = noteHeight(note, toast, interactive);
    const Rect card = at(hubMargin, y, hubInner, height, dx);
    const Control control{ControlKind::NotificationCard, std::to_string(note.id)};
    const bool critical = note.urgency == 2;
    const theme::Color base =
        critical ? theme::mix(theme::surfaceContainerHigh, theme::errorContainer, 0.35f)
                 : theme::surfaceContainerHigh;
    const bool clickable = interactive && (toast || note.clickable);
    const float radius = clickable ? b.pressedRadius(control, theme::shapeLg, theme::shapeMd)
                                   : theme::shapeLg;
    if (clickable) {
        button(control, card, radius, base, theme::onSurface, alpha);
    } else {
        shape(card, radius, faded(base, alpha));
    }
    if (critical) {
        shape(at(hubMargin + 1, y + 16, 3, height - 32, dx), 1.5f, faded(theme::error, alpha));
    }

    // The picture, or the app's first letter when it sent none.
    const Rect icon = at(hubMargin + notePad, y + notePad, noteIcon, noteIcon, dx);
    if (note.icon) {
        (b.layer ? b.layer->pictures : b.scene.pictures).push_back({icon, 10, note.icon, alpha});
    } else {
        shape(icon, 12, faded(theme::secondaryContainer, alpha));
        label(icon, initial(note.app),
              text(theme::weightBold, theme::onSecondaryContainer, theme::textLg), alpha);
    }

    const float textWidth = hubInner - noteTextX - notePad;
    label(at(hubMargin + noteTextX, y + notePad - 2, textWidth - (toast ? 52 : 26), 16, dx),
          note.app + "  \u00b7  " + note.time + (note.more > 0 ? std::format("  \u00b7  +{} more", note.more) : ""),
          text(theme::weightText, muted ? theme::outline : theme::onSurfaceVariant, theme::textSm),
          alpha, true);
    label(at(hubMargin + noteTextX, y + notePad + 20, textWidth, 20, dx), note.summary,
          text(theme::weightBold, theme::onSurface, noteTitleSize), alpha, true);
    const int lines = bodyLinesShown(note, toast);
    float next = notePad + 42;
    if (lines > 0) {
        TextStyle body = text(theme::weightText, theme::onSurfaceVariant, noteBodySize);
        body.maxLines = lines;
        label(at(hubMargin + noteTextX, y + next, textWidth, lines * noteLine, dx), note.body,
              body, alpha, true);
        next += 2 + lines * noteLine;
    }

    if (!interactive) return height;

    const Control dismiss{ControlKind::NotificationDismiss, std::to_string(note.id)};
    const Rect cross = at(hubMargin + hubInner - notePad - 22, y + notePad - 5, 22, 22, dx);
    button(dismiss, cross, b.pressedRadius(dismiss, 11, theme::shapeXs), base,
           theme::onSurface, alpha);
    label(cross, glyphClose, iconSized(theme::onSurfaceVariant, 14), alpha);
    if (toast) {
        // Silences the app: its toasts stop (it stays in the list, and the list's bell undoes it).
        const Control silence{ControlKind::NotificationMute, note.app};
        const Rect bell = at(hubMargin + hubInner - notePad - 22 - 26, y + notePad - 5, 22, 22, dx);
        button(silence, bell, b.pressedRadius(silence, 11, theme::shapeXs), base, theme::onSurface, alpha);
        label(bell, glyphBellOff, iconSized(theme::onSurfaceVariant, 14), alpha);
    }

    // Up to three buttons side by side, as wide as their labels need.
    float x = noteTextX;
    int shown = 0;
    for (const auto& [key, caption] : note.actions) {
        if (shown++ >= 3) break;
        const float width = std::clamp(static_cast<float>(caption.size()) * 7.0f + 24, 56.0f, 110.0f);
        if (x + width > hubInner - notePad) break;
        const Control action{ControlKind::NotificationAction,
                             std::to_string(note.id) + ":" + key};
        const Rect rect = at(hubMargin + x, y + next + 8, width, noteActions, dx);
        button(action, rect, b.pressedRadius(action, 15, theme::shapeSm),
               theme::secondaryContainer, theme::onSecondaryContainer, alpha);
        label(rect, caption, text(theme::weightBold, theme::onSecondaryContainer, theme::textSm),
              alpha);
        x += width + 6;
    }
    return height;
}

// The notifications, grouped by app: a heading with a mute and a clear button,
// then that app's cards. Scrolls by whole rows.
void HubBuilder::notifications(float y, float alpha, float dx) {
    const NotesView& notes = hub.notes;
    label(at(hubMargin + 6, y, 160, 32, dx),
          notes.silenced ? "Silenced" : notes.history ? "History" : "Notifications",
          text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);

    // Chips along the right: the history switch, and what clears the list.
    const auto chip = [&](const Control& control, float width, float right, const char* caption,
                          theme::Color content) {
        const Rect rect = at(hubMargin + hubInner - right - width, y, width, 32, dx);
        shape(rect, 16, faded(theme::outlineVariant, alpha));  // the outline
        button(control, {rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2}, 15,
               theme::surface, theme::onSurface, alpha);
        label(rect, caption, text(theme::weightText, content), alpha);
    };
    chip({ControlKind::NotificationsHistory}, notes.history || notes.silenced ? 64 : 88, 0,
         notes.history || notes.silenced ? "Back" : "History", theme::onSurfaceVariant);
    const bool anything = notes.silenced ? false : notes.history ? notes.kept > 0 : notes.listed > 0;
    // The muted apps, as a chip that counts them; only while there are any.
    if (!notes.silencedApps.empty() && !notes.history && !notes.silenced) {
        const float right = 88 + 8 + (anything ? 82 + 8 : 0);
        const Rect rect = at(hubMargin + hubInner - right - 52, y, 52, 32, dx);
        const Control silenced{ControlKind::NotificationsSilenced};
        shape(rect, 16, faded(theme::outlineVariant, alpha));
        button(silenced, {rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2}, 15,
               theme::tertiaryContainer, theme::onTertiaryContainer, alpha);
        label({rect.x + 6, rect.y, 22, rect.height}, glyphBellOff,
              iconSized(theme::onTertiaryContainer, 15), alpha);
        label({rect.x + 26, rect.y, 22, rect.height}, std::to_string(notes.silencedApps.size()),
              text(theme::weightBold, theme::onTertiaryContainer), alpha);
    }
    if (notes.silenced) {
        silencedList(y + 40, alpha, dx);
        return;
    }
    if (anything) {
        chip({ControlKind::NotificationsClear}, notes.history ? 64 : 82,
             (notes.history ? 64 : 88) + 8, notes.history ? "Clear" : "Clear all",
             theme::onSurfaceVariant);
    }

    const float top = y + 40;
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect area = at(hubMargin, top, hubInner, room, dx);
    b.scene.hits.push_back({area, {ControlKind::NotificationList}});

    if (notes.items.empty()) {
        const float middle = area.y + area.height / 2;
        label({area.x, middle - 40, area.width, 44}, hub.dnd ? glyphBellOff : glyphBell,
              iconSized(theme::outline, 40), alpha);
        label({area.x, middle + 8, area.width, 20}, notes.history ? "Nothing dismissed" : "No notifications",
              text(theme::weightText, theme::onSurfaceVariant), alpha);
        return;
    }

    // Rows in order: for each app a heading, then its cards.
    struct Row {
        const NotificationView* note;  // nullptr for a heading
        const std::string* app;
        std::size_t count;
        float height;
    };
    std::vector<Row> rows;
    std::vector<const std::string*> apps;
    for (const NotificationView& note : notes.items) {
        if (std::ranges::none_of(apps, [&](const std::string* app) { return *app == note.app; }))
            apps.push_back(&note.app);
    }
    for (const std::string* app : apps) {
        std::size_t count = 0;
        for (const NotificationView& note : notes.items) count += note.app == *app;
        rows.push_back({nullptr, app, count, noteGroup + 4});
        const bool folded = count > 1 && notes.folded.contains(*app);
        bool first = true;
        for (const NotificationView& note : notes.items) {
            if (note.app != *app) continue;
            if (folded && !first) break;  // only the newest of a folded group
            first = false;
            rows.push_back({&note, app, count, noteHeight(note, false, !notes.history) + noteGap});
        }
    }
    // The first row that, with everything after it, still fits.
    std::size_t last = rows.size();
    for (float used = 0; last > 0 && used + rows[last - 1].height <= room + noteGap;) {
        used += rows[--last].height;
    }
    b.scene.hiddenNotes = static_cast<int>(last);
    const std::size_t first = std::min(static_cast<std::size_t>(std::max(0, notes.scroll)), last);

    float used = 0;
    for (std::size_t i = first; i < rows.size(); ++i) {
        const Row& row = rows[i];
        if (used + row.height > room + noteGap) break;
        // A heading is not drawn alone at the foot of the list.
        if (!row.note && i + 1 < rows.size() &&
            used + row.height + rows[i + 1].height > room + noteGap)
            break;
        const float rowY = top + used;
        if (!row.note) {
            const bool muted = notes.muted.contains(*row.app);
            const bool foldable = row.count > 1;
            const bool folded = foldable && notes.folded.contains(*row.app);
            float headX = hubMargin + 6;
            if (foldable) {
                // The whole heading folds the group up or opens it.
                const Control fold{ControlKind::NotificationGroup, *row.app};
                b.scene.hits.push_back({at(hubMargin, rowY, hubInner - 68, noteGroup, dx), fold});
                label(at(headX, rowY, 20, noteGroup, dx), folded ? glyphChevronRight : glyphChevronDown,
                      iconSized(theme::onSurfaceVariant, 16), alpha);
                headX += 20;
            }
            label(at(headX, rowY, hubMargin + hubInner - 68 - headX, noteGroup, dx),
                  *row.app + (row.count > 1 ? std::format("  ({})", row.count) : ""),
                  text(theme::weightBold, muted ? theme::outline : theme::onSurfaceVariant,
                       theme::textSm),
                  alpha, true);
            if (!notes.history) {
                const Control mute{ControlKind::NotificationMute, *row.app};
                const Rect bell = at(hubMargin + hubInner - 60, rowY + 2, 26, 26, dx);
                button(mute, bell, b.pressedRadius(mute, 13, theme::shapeXs),
                       muted ? theme::tertiaryContainer : theme::surface,
                       muted ? theme::onTertiaryContainer : theme::onSurface, alpha);
                label(bell, muted ? glyphBellOff : glyphBell,
                      iconSized(muted ? theme::onTertiaryContainer : theme::onSurfaceVariant, 15),
                      alpha);
                const Control clear{ControlKind::NotificationGroupClear, *row.app};
                const Rect cross = at(hubMargin + hubInner - 30, rowY + 2, 26, 26, dx);
                button(clear, cross, b.pressedRadius(clear, 13, theme::shapeXs), theme::surface,
                       theme::onSurface, alpha);
                label(cross, glyphClose, iconSized(theme::onSurfaceVariant, 15), alpha);
            }
        } else {
            noteCard(rowY, *row.note, false, !notes.history, notes.muted.contains(*row.app),
                     alpha, dx);
        }
        used += row.height;
    }
}

// Processor, memory and graphics card: a figure, a line of detail and a graph of the last
// seconds each. A card the machine has no figure for (no graphics card we can read) is left out.
void HubBuilder::systemCard(float y, float alpha, float dx) {
    const SystemStats& stats = *hub.system;
    const Rect card = at(hubMargin, y, hubInner, systemHeight, dx);
    shape(card, theme::shapeXl, faded(theme::surfaceContainerHigh, alpha));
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
              text(theme::weightBold, theme::onSurfaceVariant, theme::textSm), alpha, true);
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

// The muted apps, one row each with a button that lets it speak again.
void HubBuilder::silencedList(float top, float alpha, float dx) {
    const NotesView& notes = hub.notes;
    constexpr float rowHeight = 44;
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect area = at(hubMargin, top, hubInner, room, dx);
    b.scene.hits.push_back({area, {ControlKind::NotificationList}});
    const std::size_t fit = std::max<std::size_t>(1, static_cast<std::size_t>(room / rowHeight));
    const std::size_t total = notes.silencedApps.size();
    b.scene.hiddenNotes = static_cast<int>(total > fit ? total - fit : 0);
    const std::size_t first = std::min(static_cast<std::size_t>(std::max(0, notes.scroll)),
                                       static_cast<std::size_t>(b.scene.hiddenNotes));
    for (std::size_t i = first; i < total && i - first < fit; ++i) {
        const std::string& app = notes.silencedApps[i];
        const float rowY = top + static_cast<float>(i - first) * rowHeight;
        shape(at(hubMargin, rowY, hubInner, rowHeight - 6, dx), 14,
              faded(theme::surfaceContainerHigh, alpha));
        label(at(hubMargin + 12, rowY, 24, rowHeight - 6, dx), glyphBellOff,
              iconSized(theme::onSurfaceVariant, 16), alpha);
        label(at(hubMargin + 42, rowY, hubInner - 42 - 100, rowHeight - 6, dx), app,
              text(theme::weightBold, theme::onSurface, theme::textSm), alpha, true);
        const Control unmute{ControlKind::NotificationMute, app};
        const Rect pill = at(hubMargin + hubInner - 92, rowY + 5, 82, rowHeight - 16, dx);
        button(unmute, pill, b.pressedRadius(unmute, (rowHeight - 16) / 2, theme::shapeXs),
               theme::primaryContainer, theme::onPrimaryContainer, alpha);
        label(pill, "Unmute", text(theme::weightText, theme::onPrimaryContainer, theme::textSm),
              alpha);
    }
}

void HubBuilder::toastStack(const ToastState& toasts) {
    layerTo(nullptr);
    // Each card is laid out top down, as a card always reads; for a bottom bar
    // the stack as a whole sits at the bottom, newest nearest the bar.
    std::vector<const ToastCard*> order;
    for (const ToastCard& toast : toasts.cards) order.push_back(&toast);
    if (toasts.atBottom) std::ranges::reverse(order);
    float total = 0;
    for (const ToastCard* toast : order) {
        total += (noteHeight(toast->note, true, true) + noteGap) * clamp01(toast->present);
    }
    // The stack starts at the surface's top edge, or ends at its bottom edge.
    float y = toasts.atBottom ? std::max(0.0f, height - total + noteGap) : 0;
    for (const ToastCard* toast : order) {
        const float present = clamp01(toast->present);
        const float cardHeight = noteHeight(toast->note, true, true);
        // The area a click may land on, for the surface's input region.
        b.scene.pills.push_back({originX + hubMargin, originY + y, hubInner, cardHeight * present});
        // A toast slides in from the edge and fades.
        noteCard(y, toast->note, true, true, false, present, (1 - present) * 48);
        y += (cardHeight + noteGap) * present;
    }
}

// Sticks and memory cards: open one, or have it ready to be unplugged. Returns the height it took.
namespace {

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

}  // namespace

// The phone on the main page: how it is doing, and what is wanted of it most.
float HubBuilder::phoneCard(float y, float alpha, float dx) {
    if (!hub.phone.installed) return 0;
    const PhoneDevice* device = hub.phone.main();
    const auto asks = std::ranges::find(hub.phone.devices, PhoneDevice::Pairing::Asks, &PhoneDevice::pairing);
    if (asks != hub.phone.devices.end()) device = &*asks;
    const Control card{ControlKind::PhoneCard};
    const Rect rect = at(hubMargin, y, hubInner, hubRow, dx);
    button(card, rect, b.pressedRadius(card, theme::shapeXl, theme::shapeSm), theme::surfaceContainerHigh, theme::onSurface, alpha);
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

// Every device KDE Connect sees, with what can be done.
void HubBuilder::phonePage(float alpha, float dx) {
    using Pairing = PhoneDevice::Pairing;
    const float right = hubMargin + hubInner;
    const Control back{ControlKind::Back};
    const Rect backRect = at(hubMargin, hubMargin, 44, 44, dx);
    button(back, backRect, b.pressedRadius(back, 22, theme::shapeSm), theme::surfaceContainerHigh, theme::onSurface, alpha);
    label(backRect, theme::glyphChevronLeft, iconSized(theme::onSurface, 22), alpha);
    label(at(hubMargin + 56, hubMargin + 3, 220, 22, dx), "Phone", text(theme::weightBold, theme::onSurface, 18), alpha, true);
    label(at(hubMargin + 56, hubMargin + 26, 220, 16, dx), hub.phone.running ? "KDE Connect" : "Starting KDE Connect\u2026",
          text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
    const Control refresh{ControlKind::PhoneRefresh};
    const Rect refreshRect = at(right - 44, hubMargin, 44, 44, dx);
    button(refresh, refreshRect, b.pressedRadius(refresh, 22, theme::shapeSm), theme::surfaceContainerHigh, theme::onSurface, alpha);
    label(refreshRect, "\U000F0450", iconSized(theme::onSurface, 20), alpha);

    // A button with words; returns where the one left of it ends.
    const auto chip = [&](const PhoneDevice& device, const char* verb, const std::string& words, float end, float y, float width, theme::Color color, theme::Color ink) {
        const Control control{ControlKind::PhoneAction, std::string(verb) + ":" + device.id};
        const Rect r = at(end - width, y, width, 32, dx);
        button(control, r, b.pressedRadius(control, 16, theme::shapeSm), color, ink, alpha);
        label(r, words, text(theme::weightBold, ink, theme::textSm), alpha);
        return end - width - 8;
    };
    float y = hubMargin + 44 + hubGap + 4;
    std::size_t shown = 0;
    for (const PhoneDevice& device : hub.phone.devices) {
        const bool here = device.connected();
        const bool asks = device.pairing == Pairing::Asks;
        const float tall = here || asks ? 112.0f : 64.0f;
        if (y + tall > height - hubMargin - 24) break;
        ++shown;
        const theme::Color color = asks ? theme::primaryContainer : here ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color ink = asks ? theme::onPrimaryContainer : here ? theme::onSecondaryContainer : theme::onSurface;
        shape(at(hubMargin, y, hubInner, tall, dx), theme::shapeXl, faded(color, alpha));
        label(at(hubMargin + 14, y, 30, 64, dx), phoneGlyph(device.kind), iconSized(ink, 22), alpha);
        float end = right - 12;
        if (device.pairing == Pairing::None) end = chip(device, "pair", "Pair", end, y + 16, 64, theme::primary, theme::onPrimary);
        else if (device.pairing == Pairing::Asked) end = chip(device, "cancel", "Cancel", end, y + 16, 72, theme::surfaceContainerHighest, theme::onSurface);
        else if (device.pairing == Pairing::Paired) {
            const bool sure = hub.phoneAsked == device.id;
            end = chip(device, "unpair", sure ? "Really?" : "Unpair", end, y + 16, 72, sure ? theme::errorContainer : faded(ink, 0.12f), sure ? theme::onErrorContainer : ink);
        }
        const float room = end - (hubMargin + 52);
        label(at(hubMargin + 52, y + 13, room, 20, dx), device.name, text(theme::weightBold, ink), alpha, true);
        label(at(hubMargin + 52, y + 33, room, 18, dx), phoneStatus(device), text(theme::weightText, ink, theme::textSm), alpha * 0.8f, true);
        if (asks) {
            end = chip(device, "accept", "Pair", right - 12, y + 68, 84, theme::primary, theme::onPrimary);
            chip(device, "cancel", "Refuse", end, y + 68, 84, faded(ink, 0.12f), ink);
        } else if (here) {
            struct Do {
                const char *verb, *glyph, *words;
                bool can;
                float share;  // of the row; the words are not equally long
            };
            const Do all[] = {{"ring", "\U000F009E", "Ring", device.rings, 0.215f}, {"files", "\U000F0552", "Send", device.takesFiles, 0.225f},
                              {"clipboard", "\U000F014C", "Clipboard", device.takesClipboard, 0.3f}, {"browse", glyphOpenFolder, "Browse", device.browses, 0.26f}};
            float x = hubMargin + 12;
            for (int i = 0; i < 4; ++i) {
                const Do& one = all[i];
                const float width = (hubInner - 24 - 3 * 6) * one.share;
                const Rect r = at(x, y + 66, width, 34, dx);
                x += width + 6;
                const Control control{ControlKind::PhoneAction, std::string(one.verb) + ":" + device.id};
                const float dim = one.can ? 1.0f : 0.4f;
                if (one.can) button(control, r, b.pressedRadius(control, 17, theme::shapeSm), faded(ink, 0.12f), ink, alpha);
                else shape(r, 17, faded(ink, 0.06f * alpha));
                label({r.x + 7, r.y, 17, r.height}, one.glyph, iconSized(ink, 15), alpha * dim);
                label({r.x + 26, r.y, r.width - 26, r.height}, one.words, text(theme::weightText, ink, theme::textSm), alpha * dim, true);
            }
        }
        y += tall + 6;
    }
    const std::size_t more = hub.phone.devices.size() - shown;
    if (more > 0) {
        label(at(hubMargin, y + 4, hubInner, 18, dx), "and " + std::to_string(more) + " more", text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
    } else if (hub.phone.devices.empty()) {
        const float middle = height / 2;
        label(at(hubMargin, middle - 50, hubInner, 44, dx), theme::glyphPhone, iconSized(theme::outline, 40), alpha);
        label(at(hubMargin, middle + 2, hubInner, 20, dx), "No device found yet", text(theme::weightText, theme::onSurface), alpha);
        label(at(hubMargin, middle + 26, hubInner, 18, dx), "Open KDE Connect on the phone, on the same network",
              text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
    }
}

float HubBuilder::drivesCard(float y, float alpha, float dx) {
    if (hub.drives.empty()) return 0;
    constexpr float row = 52;
    const std::size_t count = std::min<std::size_t>(hub.drives.size(), 4);
    const float cardHeight = static_cast<float>(count) * row + 8;
    shape(at(hubMargin, y, hubInner, cardHeight, dx), theme::shapeXl, faded(theme::surfaceContainerHigh, alpha));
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

void HubBuilder::mainPage(float alpha, float dx) {
    float y = hubMargin;
    banner(y, alpha, dx);
    y += hubBanner + hubGap;
    levelRow(y, true, alpha, dx);
    y += hubRow + hubGap;
    if (hub.backlight) {
        levelRow(y, false, alpha, dx);
        y += hubRow + hubGap;
    }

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

    y += phoneCard(y, alpha, dx);
    if (hub.system) {
        systemCard(y, alpha, dx);
        y += systemHeight + hubGap;
    }
    y += drivesCard(y, alpha, dx);
    const float player = playerCard(y, alpha, dx);
    if (player > 0) y += player + hubGap + 6;
    notifications(y, alpha, dx);
}

// The Bluetooth page: a header with the adapter switch and scan button, then
// the devices, which scroll when there are more than fit.
void HubBuilder::bluetoothPage(float alpha, float dx) {
    const BluetoothState& bt = hub.bluetooth;
    const bool usable = bt.available && bt.powered;
    const float right = hubMargin + hubInner;

    const Control back{ControlKind::Back};
    const Rect backRect = at(hubMargin, hubMargin, 44, 44, dx);
    button(back, backRect, b.pressedRadius(back, 22, theme::shapeSm), theme::surfaceContainerHigh,
           theme::onSurface, alpha);
    label(backRect, theme::glyphChevronLeft, iconSized(theme::onSurface, 22), alpha);

    label(at(hubMargin + 56, hubMargin + 3, 160, 22, dx), "Bluetooth",
          text(theme::weightBold, theme::onSurface, 18), alpha, true);
    label(at(hubMargin + 56, hubMargin + 26, 160, 16, dx),
          !bt.available ? "Not available" : !bt.powered ? "Off" : bt.discovering ? "Scanning…" : "On",
          text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);

    // The adapter switch.
    const Control power{ControlKind::BluetoothPower};
    const Rect switchRect = at(right - 44, hubMargin, 44, 44, dx);
    const theme::Color switchColor = usable ? theme::primary : theme::surfaceContainerHighest;
    const theme::Color switchContent = usable ? theme::onPrimary : theme::onSurface;
    const float switchRadius = b.pressedRadius(power, usable ? 22 : theme::shapeMd, theme::shapeSm);
    if (bt.available) {
        button(power, switchRect, switchRadius, switchColor, switchContent, alpha);
    } else {
        shape(switchRect, switchRadius, faded(switchColor, alpha));
    }
    label(switchRect, usable ? theme::glyphBluetooth : theme::glyphBluetoothOff,
          iconSized(switchContent, 20), bt.available ? alpha : alpha * 0.38f);

    // Scan.
    const Control scan{ControlKind::BluetoothScan};
    const Rect scanRect = at(right - 44 - 8 - 44, hubMargin, 44, 44, dx);
    const bool scanning = bt.discovering;
    const theme::Color scanColor = scanning ? theme::secondaryContainer : theme::surfaceContainerHigh;
    const theme::Color scanContent = scanning ? theme::onSecondaryContainer : theme::onSurface;
    if (usable) {
        button(scan, scanRect, b.pressedRadius(scan, scanning ? theme::shapeMd : 22, theme::shapeSm),
               scanColor, scanContent, alpha);
    } else {
        shape(scanRect, 22, faded(scanColor, alpha));
    }
    label(scanRect, glyphScan, iconSized(scanContent, 20), usable ? alpha : alpha * 0.38f);

    // A pairing that needs the person: a card above the devices with the code and the answers.
    float top = hubMargin + 44 + hubGap + 4;
    using PromptKind = BluetoothState::Prompt::Kind;
    if (usable && bt.prompt.kind != PromptKind::None) {
        const BluetoothState::Prompt& ask = bt.prompt;
        const bool showsCode = ask.kind == PromptKind::Confirm || ask.kind == PromptKind::Show;
        const bool typing = ask.kind == PromptKind::Enter;
        const float cardHeight = showsCode || typing ? 150.0f : 108.0f;
        const Rect card = at(hubMargin, top, hubInner, cardHeight, dx);
        shape(card, theme::shapeLg, faded(theme::primaryContainer, alpha));
        const theme::Color ink = theme::onPrimaryContainer;
        label({card.x + 18, card.y + 14, card.width - 36, 20}, "Pairing with " + ask.name,
              text(theme::weightBold, ink), alpha, true);
        const char* how = ask.kind == PromptKind::Confirm    ? "Does the device show this code?"
                          : ask.kind == PromptKind::Authorize ? "Allow it to pair with this computer?"
                          : ask.kind == PromptKind::Show      ? "Type this code on the device, then press its Enter key"
                          : ask.digits                        ? "Type the 6-digit code the device shows"
                                                              : "Type the device's PIN (often 0000 or 1234)";
        label({card.x + 18, card.y + 36, card.width - 36, 16}, how,
              text(theme::weightText, ink, theme::textSm), alpha * 0.8f, true);
        if (showsCode) {
            // Three and three, as phones show it.
            std::string code = ask.code;
            if (code.size() == 6) code = code.substr(0, 3) + "\u2009" + code.substr(3);
            label({card.x + 18, card.y + 58, card.width - 36, 40}, code, text(theme::weightBold, ink, 30), alpha, true);
            if (ask.kind == PromptKind::Show && ask.entered >= 0) {
                for (int d = 0; d < 6; ++d) {
                    const Rect dot{card.x + card.width - 18 - (6 - d) * 14.0f, card.y + 74, 8, 8};
                    shape(dot, 4, faded(ink, alpha * (d < ask.entered ? 1.0f : 0.25f)));
                }
            }
        } else if (typing) {
            const Rect field{card.x + 14, card.y + 60, card.width - 28, 40};
            shape(field, 20, faded(theme::surface, alpha));
            const std::string shown = hub.bluetoothTyped.empty() ? (ask.digits ? "123456" : "0000") : hub.bluetoothTyped;
            label({field.x + 16, field.y, field.width - 32, field.height}, shown,
                  text(theme::weightBold, hub.bluetoothTyped.empty() ? theme::outline : theme::onSurface, theme::textLg),
                  alpha, true);
        }
        // The answers, at the bottom right.
        float x = card.x + card.width - 14;
        const float y = card.y + cardHeight - 14 - 32;
        if (ask.kind != PromptKind::Show) {
            const Control yes{ControlKind::BluetoothAccept};
            const Rect r{x - 84, y, 84, 32};
            button(yes, r, b.pressedRadius(yes, 16, theme::shapeSm), theme::primary, theme::onPrimary, alpha);
            label(r, ask.kind == PromptKind::Confirm ? "It matches" : "Pair",
                  text(theme::weightBold, theme::onPrimary, theme::textSm), alpha);
            x = r.x - 8;
        }
        const Control no{ControlKind::BluetoothReject};
        const Rect r{x - 84, y, 84, 32};
        button(no, r, b.pressedRadius(no, 16, theme::shapeSm), faded(ink, 0.12f), ink, alpha);
        label(r, "Cancel", text(theme::weightText, ink, theme::textSm), alpha);
        top += cardHeight + hubGap;
    }

    // The devices.
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect list = at(hubMargin, top, hubInner, room, dx);
    if (alpha > 0.5f) b.scene.hits.push_back({list, {ControlKind::BluetoothList}});

    const int count = static_cast<int>(bt.devices.size());
    const int fit = std::max(1, static_cast<int>((room + hubDevicePitch - hubDeviceRow) / hubDevicePitch));
    if (alpha > 0.5f) b.scene.hiddenDevicesBt = std::max(0, count - fit);
    if (count == 0 || !usable) {
        label({list.x, list.y + room / 2 - 40, list.width, 44},
              usable ? theme::glyphBluetooth : theme::glyphBluetoothOff,
              iconSized(theme::outline, 40), alpha);
        label({list.x, list.y + room / 2 + 8, list.width, 20},
              !bt.available ? "Bluetooth isn't running"
              : !bt.powered ? "Bluetooth is off"
                            : "No devices. Scan to find some.",
              text(theme::weightText, theme::onSurfaceVariant), alpha);
        return;
    }
    const int first = std::clamp(hub.bluetoothScroll, 0, std::max(0, count - fit));
    for (int i = 0; i < fit && first + i < count; ++i) {
        const BluetoothState::Device& device = bt.devices[first + i];
        const float rowY = top + i * hubDevicePitch;
        const Rect rect = at(hubMargin, rowY, hubInner, hubDeviceRow, dx);
        const Control control{ControlKind::BluetoothDevice, device.path};
        const bool joined = device.connected;
        const theme::Color color = joined ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color content = joined ? theme::onSecondaryContainer : theme::onSurface;
        button(control, rect, b.pressedRadius(control, theme::shapeLg, theme::shapeSm), color,
               content, alpha);
        label({rect.x + 12, rect.y, 32, rect.height}, bluetoothGlyph(device.icon),
              iconSized(content, 22), alpha);
        const float textRight = joined && !device.busy ? 110.0f : 14.0f;
        std::string status = device.busy ? (device.connected ? "Disconnecting…"
                                            : device.paired  ? "Connecting…"
                                                             : "Pairing…")
                             : device.connected ? "Connected"
                             : device.paired    ? "Paired"
                             : device.path == bt.failed ? "Couldn't pair. Click to try again"
                                                : "Available";
        if (joined && !device.busy && device.battery >= 0)
            status += std::format(" · {}%", device.battery);
        label({rect.x + 54, rect.y + 11, rect.width - 54 - textRight, 20}, device.name,
              text(theme::weightText, content), alpha, true);
        label({rect.x + 54, rect.y + 32, rect.width - 54 - textRight, 16}, status,
              text(theme::weightText, content, theme::textSm), alpha * 0.7f, true);
        if (joined && !device.busy) {
            const Control disconnect{ControlKind::BluetoothDisconnect, device.path};
            const Rect chip = {rect.x + rect.width - 100, rect.y + 16, 88, 28};
            button(disconnect, chip, b.pressedRadius(disconnect, 14, theme::shapeSm),
                   faded(theme::onSecondaryContainer, 0.14f), theme::onSecondaryContainer, alpha);
            label(chip, "Disconnect", text(theme::weightText, theme::onSecondaryContainer,
                                           theme::textSm), alpha);
        }
    }
}

// The Wi-Fi page: a header with the radio switch and scan button, then the
// networks in range, which scroll when there are more than fit. The network
// being given a password is a taller card with the field in it.
void HubBuilder::linkRow(const Rect& rect, const LinksState::Link& link, float alpha) {
    const Control control{ControlKind::NetLink, link.id};
    const theme::Color color = link.active ? theme::secondaryContainer : theme::surfaceContainerHigh;
    const theme::Color content = link.active ? theme::onSecondaryContainer : theme::onSurface;
    const bool usable = link.vpn || link.cable || link.active;
    const float radius = b.pressedRadius(control, theme::shapeLg, theme::shapeSm);
    if (usable) button(control, rect, radius, color, content, alpha);
    else shape(rect, radius, faded(color, alpha));
    const float dim = usable ? 1.0f : 0.5f;
    label({rect.x + 12, rect.y, 32, rect.height}, link.vpn ? glyphVpn : glyphCable, iconSized(content, 22), alpha * dim);
    std::string status = link.busy ? (link.active ? "Disconnecting\u2026" : "Connecting\u2026")
                         : link.active ? "Connected"
                         : !link.cable ? "No cable"
                                       : "Not connected";
    if (!link.detail.empty()) status += " \u00b7 " + link.detail;
    const bool failed = !link.error.empty();
    if (failed) status = link.error;
    const float chip = link.active && !link.busy ? 88.0f : 0.0f;
    const float textRight = chip > 0 ? chip + 22 : 14.0f;
    label({rect.x + 54, rect.y + 11, rect.width - 54 - textRight, 20}, link.vpn ? link.name : "Wired \u00b7 " + link.name,
          text(theme::weightText, content), alpha * dim, true);
    label({rect.x + 54, rect.y + 32, rect.width - 54 - textRight, 16}, status,
          text(theme::weightText, failed ? theme::error : content, theme::textSm), alpha * dim * (failed ? 1.0f : 0.7f), true);
    if (chip > 0) {
        const Rect r{rect.x + rect.width - chip - 12, rect.y + 16, chip, 28};
        shape(r, 14, faded(content, 0.14f * alpha));
        label(r, "Disconnect", text(theme::weightText, content, theme::textSm), alpha);
    }
}

void HubBuilder::wifiPage(float alpha, float dx) {
    const WifiState& wf = hub.wifi;
    const bool usable = wf.available && wf.enabled;
    const float right = hubMargin + hubInner;

    const Control back{ControlKind::Back};
    const Rect backRect = at(hubMargin, hubMargin, 44, 44, dx);
    button(back, backRect, b.pressedRadius(back, 22, theme::shapeSm), theme::surfaceContainerHigh,
           theme::onSurface, alpha);
    label(backRect, theme::glyphChevronLeft, iconSized(theme::onSurface, 22), alpha);

    std::string subtitle = !wf.available ? "Not available"
                           : !wf.enabled ? "Off"
                           : wf.connecting() ? "Connecting…"
                           : wf.active() ? "Connected to " + wf.active()->ssid
                           : wf.scanning ? "Scanning…"
                                         : "Not connected";
    const std::vector<LinksState::Link>& links = hub.links.links;
    if (hub.links.wired() && !wf.active() && !wf.connecting()) subtitle = "Connected by cable";
    else if (!wf.available && !links.empty()) subtitle = "Not connected";
    const float titleWidth = hubInner - 56 - 104;
    label(at(hubMargin + 56, hubMargin + 3, titleWidth, 22, dx), links.empty() ? "Wi-Fi" : "Network",
          text(theme::weightBold, theme::onSurface, 18), alpha, true);
    label(at(hubMargin + 56, hubMargin + 26, titleWidth, 16, dx), subtitle,
          text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);

    if (wf.available || links.empty()) {
        // The radio switch.
        const Control power{ControlKind::WifiPower};
        const Rect switchRect = at(right - 44, hubMargin, 44, 44, dx);
        const theme::Color switchColor = usable ? theme::primary : theme::surfaceContainerHighest;
        const theme::Color switchContent = usable ? theme::onPrimary : theme::onSurface;
        const float switchRadius = b.pressedRadius(power, usable ? 22 : theme::shapeMd, theme::shapeSm);
        if (wf.available) {
            button(power, switchRect, switchRadius, switchColor, switchContent, alpha);
        } else {
            shape(switchRect, switchRadius, faded(switchColor, alpha));
        }
        label(switchRect, usable ? glyphWifi : glyphWifiOff, iconSized(switchContent, 20),
              wf.available ? alpha : alpha * 0.38f);

        // Scan again.
        const Control scan{ControlKind::WifiScan};
        const Rect scanRect = at(right - 44 - 8 - 44, hubMargin, 44, 44, dx);
        const theme::Color scanColor = wf.scanning ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color scanContent = wf.scanning ? theme::onSecondaryContainer : theme::onSurface;
        if (usable) {
            button(scan, scanRect,
                   b.pressedRadius(scan, wf.scanning ? theme::shapeMd : 22, theme::shapeSm), scanColor,
                   scanContent, alpha);
        } else {
            shape(scanRect, 22, faded(scanColor, alpha));
        }
        label(scanRect, glyphRefresh, iconSized(scanContent, 20), usable ? alpha : alpha * 0.38f);
    }

    // The networks.
    const float top = hubMargin + 44 + hubGap + 4;
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect list = at(hubMargin, top, hubInner, room, dx);
    if (alpha > 0.5f) b.scene.hits.push_back({list, {ControlKind::WifiList}});

    // Cables and VPNs first, then the networks, in one list.
    const int linkCount = static_cast<int>(links.size());
    const int count = linkCount + (usable ? static_cast<int>(wf.networks.size()) : 0);
    if (count == 0) {
        label({list.x, list.y + room / 2 - 40, list.width, 44}, usable ? glyphWifi : glyphWifiOff,
              iconSized(theme::outline, 40), alpha);
        label({list.x, list.y + room / 2 + 8, list.width, 20},
              !wf.available ? "NetworkManager isn't running"
              : !wf.enabled ? "Wi-Fi is off"
                            : "No networks found",
              text(theme::weightText, theme::onSurfaceVariant), alpha);
        return;
    }

    constexpr float promptHeight = 156, gap = hubDevicePitch - hubDeviceRow;
    const auto heightOf = [&](int i) {
        if (i < linkCount) return hubDeviceRow;
        const WifiState::Network& network = wf.networks[static_cast<std::size_t>(i - linkCount)];
        return hub.prompt.open && network.ssid == hub.prompt.ssid ? promptHeight : hubDeviceRow;
    };
    // The first row that can be the top one with everything below it in view.
    int lastFirst = count - 1;
    for (float used = 0; lastFirst >= 0; --lastFirst) {
        used += heightOf(lastFirst) + (used > 0 ? gap : 0);
        if (used > room) break;
    }
    lastFirst = std::clamp(lastFirst + 1, 0, count - 1);
    if (alpha > 0.5f) b.scene.hiddenNetworks = lastFirst;
    const int first = std::clamp(hub.wifiScroll, 0, lastFirst);

    float rowY = top;
    for (int i = first; i < count; ++i) {
        const float rowHeight = heightOf(i);
        if (i > first && rowY - top + rowHeight > room) break;
        const Rect rect = at(hubMargin, rowY, hubInner, rowHeight, dx);
        rowY += rowHeight + gap;
        if (i < linkCount) {
            linkRow(rect, links[static_cast<std::size_t>(i)], alpha);
            continue;
        }
        const WifiState::Network& network = wf.networks[static_cast<std::size_t>(i - linkCount)];
        const bool asking = hub.prompt.open && network.ssid == hub.prompt.ssid;

        const Control control{ControlKind::WifiNetwork, network.ssid};
        const bool joined = network.active;
        const theme::Color color = joined ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color content = joined ? theme::onSecondaryContainer : theme::onSurface;
        const Rect head = {rect.x, rect.y, rect.width, hubDeviceRow};
        if (asking) {
            shape(rect, theme::shapeLg, faded(color, alpha));
            if (alpha > 0.5f) b.scene.hits.push_back({rect, {ControlKind::WifiField}});
            button(control, head, b.pressedRadius(control, theme::shapeLg, theme::shapeSm),
                   theme::surfaceContainerHigh, content, alpha);
        } else {
            button(control, rect, b.pressedRadius(control, theme::shapeLg, theme::shapeSm), color,
                   content, alpha);
        }
        const bool locked = network.security != WifiState::Security::Open;
        label({head.x + 12, head.y, 32, head.height}, wifiGlyph(network.strength, locked),
              iconSized(content, 22), alpha);

        const bool canForget = network.saved && !network.active && !network.busy;
        const bool canDisconnect = network.active && !network.busy;
        const float chipWidth = canDisconnect ? 88.0f : canForget ? 60.0f : 0.0f;
        const float textRight = chipWidth > 0 ? chipWidth + 22 : 14.0f;
        const bool failed = !wf.error.empty() && wf.errorSsid == network.ssid;
        std::string status;
        if (failed) {
            status = wf.error;
        } else if (asking) {
            status = "Enter the password";
        } else {
            status = network.active ? "Connected" : network.busy ? "Connecting…"
                                                     : network.saved ? "Saved" : "";
            const char* kind = network.security == WifiState::Security::Open ? "Open"
                               : network.security == WifiState::Security::Password ? "Secured"
                                                                                   : "Not supported";
            if (!status.empty()) status += " · ";
            status += kind;
        }
        label({head.x + 54, head.y + 11, head.width - 54 - textRight, 20}, network.ssid,
              text(theme::weightText, content), alpha, true);
        label({head.x + 54, head.y + 32, head.width - 54 - textRight, 16}, status,
              text(theme::weightText, failed ? theme::error : content, theme::textSm),
              alpha * (failed ? 1.0f : 0.7f), true);
        if (chipWidth > 0) {
            const Control chipControl{canDisconnect ? ControlKind::WifiDisconnect
                                                    : ControlKind::WifiForget,
                                      network.ssid};
            const Rect chip = {head.x + head.width - chipWidth - 12, head.y + 16, chipWidth, 28};
            button(chipControl, chip, b.pressedRadius(chipControl, 14, theme::shapeSm),
                   faded(content, 0.14f), content, alpha);
            label(chip, canDisconnect ? "Disconnect" : "Forget",
                  text(theme::weightText, content, theme::textSm), alpha);
        }
        if (!asking) continue;

        // The password field.
        const WifiPrompt& prompt = hub.prompt;
        const Rect field = {rect.x + 12, rect.y + 66, rect.width - 24 - 44, 40};
        shape({field.x - 1.5f, field.y - 1.5f, field.width + 3, field.height + 3}, theme::shapeMd + 1.5f,
              faded(theme::primary, alpha));
        shape(field, theme::shapeMd, faded(theme::surfaceContainerHighest, alpha));
        const Rect inner = {field.x + 14, field.y, wifiFieldTextWidth + 8, field.height};
        if (prompt.empty) {
            label(inner, "Password", text(theme::weightText, theme::onSurfaceVariant), alpha * 0.7f,
                  true);
        } else {
            label(inner, prompt.shown, wifiFieldStyle(), alpha, true);
        }
        shape({inner.x + prompt.caretX, field.y + 9, 1.5f, field.height - 18}, 0.75f,
              faded(theme::primary, alpha));
        const Control reveal{ControlKind::WifiReveal};
        const Rect eye = {rect.x + rect.width - 12 - 36, rect.y + 68, 36, 36};
        button(reveal, eye, b.pressedRadius(reveal, 18, theme::shapeSm),
               faded(theme::onSurface, 0.0f), theme::onSurfaceVariant, alpha);
        label(eye, prompt.revealed ? glyphEyeOff : glyphEye, iconSized(theme::onSurfaceVariant, 20),
              alpha);

        // Cancel and connect.
        const Control cancel{ControlKind::WifiCancel};
        const Rect cancelRect = {rect.x + rect.width - 12 - 104 - 8 - 84, rect.y + 112, 84, 36};
        button(cancel, cancelRect, b.pressedRadius(cancel, 18, theme::shapeSm),
               faded(theme::onSurface, 0.10f), theme::onSurface, alpha);
        label(cancelRect, "Cancel", text(theme::weightText, theme::onSurface), alpha);
        const Control send{ControlKind::WifiConnect};
        const Rect sendRect = {rect.x + rect.width - 12 - 104, rect.y + 112, 104, 36};
        if (prompt.ready) {
            button(send, sendRect, b.pressedRadius(send, 18, theme::shapeSm), theme::primary,
                   theme::onPrimary, alpha);
            label(sendRect, "Connect", text(theme::weightBold, theme::onPrimary), alpha);
        } else {
            shape(sendRect, 18, faded(theme::onSurface, 0.12f * alpha));
            label(sendRect, "Connect", text(theme::weightBold, theme::onSurface), alpha * 0.38f);
        }
    }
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
    shape({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeXl + 1,
          faded(theme::outlineVariant, a));
    shape(card, theme::shapeXl, faded(theme::surfaceContainerHighest, a));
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

// ---- The cover's colours -------------------------------------------------

struct Hsl {
    float h, s, l;
};

Hsl toHsl(float r, float g, float b) {
    const float high = std::max({r, g, b}), low = std::min({r, g, b});
    const float l = (high + low) / 2, d = high - low;
    if (d < 1e-6f) return {0, 0, l};
    const float s = d / (1 - std::abs(2 * l - 1));
    float h;
    if (high == r) h = std::fmod((g - b) / d, 6.0f);
    else if (high == g) h = (b - r) / d + 2;
    else h = (r - g) / d + 4;
    h /= 6;
    if (h < 0) h += 1;
    return {h, s, l};
}

theme::Color fromHsl(float h, float s, float l) {
    const float c = (1 - std::abs(2 * l - 1)) * s;
    const float x = c * (1 - std::abs(std::fmod(h * 6, 2.0f) - 1));
    const float m = l - c / 2;
    float r = 0, g = 0, b = 0;
    switch (static_cast<int>(h * 6) % 6) {
        case 0: r = c; g = x; break;
        case 1: r = x; g = c; break;
        case 2: g = c; b = x; break;
        case 3: g = x; b = c; break;
        case 4: r = x; b = c; break;
        default: r = c; b = x; break;
    }
    return {r + m, g + m, b + m, 1.0f};
}

// The picture averaged down to side × side pixels (premultiplied RGBA).
std::vector<float> shrink(const Image& image, int side) {
    std::vector<float> out(static_cast<std::size_t>(side) * side * 4, 0.0f);
    if (image.size <= 0) return out;
    if (image.size < side) {  // a small cover is enlarged, not averaged
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const unsigned char* pixel = &image.pixels[(static_cast<std::size_t>(y * image.size / side) *
                                                                image.size + x * image.size / side) * 4];
                for (int k = 0; k < 4; ++k) out[(static_cast<std::size_t>(y) * side + x) * 4 + k] = pixel[k] / 255.0f;
            }
        }
        return out;
    }
    std::vector<int> counts(static_cast<std::size_t>(side) * side, 0);
    for (int y = 0; y < image.size; ++y) {
        for (int x = 0; x < image.size; ++x) {
            const int cell = (y * side / image.size) * side + x * side / image.size;
            const unsigned char* pixel = &image.pixels[(static_cast<std::size_t>(y) * image.size + x) * 4];
            for (int k = 0; k < 4; ++k) out[cell * 4 + k] += pixel[k] / 255.0f;
            ++counts[cell];
        }
    }
    for (int cell = 0; cell < side * side; ++cell) {
        if (counts[cell] == 0) continue;
        for (int k = 0; k < 4; ++k) out[cell * 4 + k] /= counts[cell];
    }
    return out;
}

}  // namespace

std::optional<CoverTint> coverTint(const Image& cover) {
    const std::vector<float> small = shrink(cover, 16);
    double r = 0, g = 0, b = 0, weight = 0;
    for (std::size_t i = 0; i + 3 < small.size(); i += 4) {
        const float a = small[i + 3];
        if (a < 0.05f) continue;
        const float pr = small[i] / a, pg = small[i + 1] / a, pb = small[i + 2] / a;
        const Hsl hsl = toHsl(pr, pg, pb);
        const double k = hsl.s * hsl.s * std::max(0.05f, 1 - std::abs(hsl.l - 0.5f) * 1.6f) + 0.001;
        r += pr * k;
        g += pg * k;
        b += pb * k;
        weight += k;
    }
    if (weight <= 0) return std::nullopt;
    const Hsl average = toHsl(static_cast<float>(r / weight), static_cast<float>(g / weight),
                              static_cast<float>(b / weight));
    if (average.s < 0.12f) return std::nullopt;
    return CoverTint{fromHsl(average.h, std::clamp(average.s, 0.5f, 0.9f), 0.76f),
                     fromHsl(average.h, std::min(0.5f, average.s), 0.13f),
                     fromHsl(average.h, std::min(0.55f, average.s * 0.7f), 0.3f)};
}

std::shared_ptr<const Image> blurredCover(const Image& cover) {
    // A gaussian blur of about a third of 48 px at the size the player card shows it (bar-new
    // blurs the 240 px copy by 48 px): three box passes of radius 6 on 160 px come to that.
    constexpr int side = 160, radius = 6, span = 2 * radius + 1;
    std::vector<float> pixels = shrink(cover, side);
    std::vector<float> scratch(pixels.size());
    for (int pass = 0; pass < 3; ++pass) {
        for (int direction = 0; direction < 2; ++direction) {
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    for (int k = 0; k < 4; ++k) {
                        float sum = 0;
                        for (int d = -radius; d <= radius; ++d) {
                            const int sx = direction == 0 ? std::clamp(x + d, 0, side - 1) : x;
                            const int sy = direction == 1 ? std::clamp(y + d, 0, side - 1) : y;
                            sum += pixels[(sy * side + sx) * 4 + k];
                        }
                        scratch[(y * side + x) * 4 + k] = sum / span;
                    }
                }
            }
            pixels.swap(scratch);
        }
    }
    auto image = std::make_shared<Image>();
    image->id = newImageId();
    image->size = side;
    image->pixels.resize(pixels.size());
    for (std::size_t i = 0; i < pixels.size(); ++i)
        image->pixels[i] = static_cast<unsigned char>(std::clamp(pixels[i], 0.0f, 1.0f) * 255 + 0.5f);
    return image;
}

Scene layoutHub(float width, float height, const HubState& state, const Interaction& ui) {
    (void)width;
    HubBuilder builder{state, ui, height};
    builder.build();
    return std::move(builder.b.scene);
}

TextStyle wifiFieldStyle() { return text(theme::weightText, theme::onSurface, 16); }

TextStyle lyricStyle(bool current) {
    return text(theme::weightBold, theme::onSurface, current ? 24 : 18);
}

TextStyle overviewQueryStyle() { return text(theme::weightText, theme::onSurface, 16); }
TextStyle switcherQueryStyle() { return text(theme::weightText, theme::onSurface, 16); }
TextStyle launcherQueryStyle() { return text(theme::weightText, theme::onSurface, 17); }
TextStyle launcherValueStyle() { return text(theme::weightBold, theme::onSurface, theme::textMd); }
TextStyle launcherMenuStyle() { return text(theme::weightText, theme::onSurface, theme::textMd); }

TextStyle pillTitleStyle() { return text(theme::weightText, theme::onSurface); }

TextStyle lyricRomanStyle(bool current) {
    return text(theme::weightText, theme::onSurfaceVariant, current ? 15 : 13);
}
std::shared_ptr<const std::vector<LyricRows>> measureLyrics(const Renderer& measure, const LyricLines& lines, float width, bool lock,
                                                             bool romanized) {
    auto rows = std::make_shared<std::vector<LyricRows>>();
    const auto style = lock ? lockLyricStyle : lyricStyle;
    for (std::size_t i = 0; i < lines.text.size(); ++i) {
        LyricRows row{measure.textLines(lines.text[i], style(false), width), measure.textLines(lines.text[i], style(true), width)};
        if (romanized && i < lines.roman.size() && !lines.roman[i].empty()) {
            row.romanSmall = std::max(1, measure.textLines(lines.roman[i], lyricRomanStyle(false), width));
            row.romanLarge = std::max(1, measure.textLines(lines.roman[i], lyricRomanStyle(true), width));
        }
        rows->push_back(row);
    }
    return rows;
}
TextStyle lockLyricStyle(bool current) {
    return text(theme::weightBold, theme::onSurface, current ? 24 : 15);
}

Scene layoutSong(float width, float height, const SongState& song, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;  // the card reads top down whichever edge it is at
    Builder b{dummy, ui, height, {}};
    const float present = song.present;
    const float alpha = clamp01(present * 1.4f);
    // It comes from the bar's edge: down from the top, up from the bottom.
    const float slide = (1 - present) * (songCardHeight + 2 * songSurfaceMargin);
    const float x = std::round((width - songCardWidth) / 2);
    const float y = song.atBottom ? height - songSurfaceMargin - songCardHeight + slide
                                  : songSurfaceMargin - slide;
    const Rect card{x, y, songCardWidth, songCardHeight};
    constexpr float radius = songCardHeight / 2;

    // Under the dimming: the cover, blurred.
    b.layer = nullptr;
    b.shapeOnScreen(card, radius, faded(theme::surfaceContainerHigh, alpha));
    if (song.blurred) b.scene.status.pictures.push_back({card, radius, song.blurred, alpha, true});  // filled, not stretched
    b.layer = &b.scene.deviceList;
    // Keeps the text readable whatever the cover looks like.
    const theme::Color accent = song.tint ? song.tint->accent : theme::primaryContainer;
    const theme::Color onAccent = song.tint ? song.tint->base : theme::onPrimaryContainer;
    b.shapeOnScreen(card, radius,
                    faded(song.tint ? song.tint->base : theme::surface, (song.blurred ? 0.64f : 0.62f) * alpha));
    b.scene.pills.push_back(card);
    b.scene.hits.push_back({card, {ControlKind::SongCard}});

    const MediaState& now = song.media;
    const Rect art{x + 13, y + (songCardHeight - 58) / 2, 58, 58};
    if (now.art) {
        b.scene.deviceList.pictures.push_back({art, theme::shapeMd, now.art, alpha});
    } else {
        b.shapeOnScreen(art, theme::shapeMd, faded(theme::primaryContainer, alpha));
        b.label(art, theme::glyphMusic,
                {theme::fontIcon, 24, 400, faded(theme::onPrimaryContainer, alpha), true});
    }

    constexpr float controlsWidth = 38 + 4 + 48 + 4 + 38;
    const float controlsX = x + songCardWidth - 20 - controlsWidth;
    const float textX = art.x + art.width + 16;
    const float textWidth = controlsX - 14 - textX;
    std::string detail = now.artist;
    if (!now.album.empty()) detail += (detail.empty() ? "" : "  \u2022  ") + now.album;
    b.label({textX, y + 20, textWidth, 22}, now.title,
            text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);
    b.label({textX, y + 45, textWidth, 18}, detail,
            text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);

    const auto transport = [&](ControlKind kind, float size, float left, const char* glyph,
                               bool enabled, float shapeRadius, theme::Color fill,
                               theme::Color ink, float glyphSize) {
        const Rect rect{left, y + (songCardHeight - size) / 2, size, size};
        const Control control{kind};
        const float round = b.pressedRadius(control, shapeRadius, theme::shapeSm);
        if (enabled) {
            b.buttonOnScreen(control, rect, round, faded(fill, alpha), ink);
        } else if (fill.a > 0) {
            b.shapeOnScreen(rect, round, faded(fill, alpha));
        }
        b.label(rect, glyph, {theme::fontIcon, glyphSize, 400, faded(ink, alpha * (enabled ? 1.0f : 0.38f)), true});
    };
    const theme::Color none = faded(theme::onSurface, 0.0f);
    transport(ControlKind::Previous, 38, controlsX, theme::glyphPrev, now.canPrevious, 19, none,
              theme::onSurface, 20);
    transport(ControlKind::Play, 48, controlsX + 42, now.playing ? theme::glyphPause : theme::glyphPlay,
              now.canToggle, now.playing ? 24.0f : 16.0f, accent, onAccent, 24);
    transport(ControlKind::Next, 38, controlsX + 42 + 52, theme::glyphNext, now.canNext, 19, none,
              theme::onSurface, 20);
    return std::move(b.scene);
}

Scene layoutToasts(float width, float height, const ToastState& toasts, const Interaction& ui) {
    (void)width;
    HubState shell;
    shell.slide = 1;  // the card column sits where the panel's would
    HubBuilder builder{shell, ui, height};
    builder.toastStack(toasts);
    return std::move(builder.b.scene);
}

// ---- The on-screen display ----------------------------------------------------

TextStyle osdTitleStyle() { return text(theme::weightBold, theme::onSurface, theme::textLg); }
TextStyle osdSubtitleStyle() { return text(theme::weightText, theme::onSurfaceVariant, theme::textSm); }
float osdCardWidthFor(float titleWidth, float subtitleWidth) {
    return std::ceil(10 + 44 + 12 + std::max(titleWidth, subtitleWidth) + 24);
}
const char* osdBluetoothGlyph(const std::string& kind) { return bluetoothGlyph(kind); }
const char* osdVolumeGlyph(float level, bool muted) { return volumeGlyph(level, muted); }

Scene layoutOsd(float width, float height, const OsdState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    if (state.present <= 0.001f) return std::move(b.scene);
    const float alpha = clamp01(state.present * 1.6f);
    const float mix = clamp01(state.bar);
    const float w = std::round(lerp(state.cardWidth, osdBarWidth, mix));
    const float h = std::round(lerp(osdCardHeight, 44.0f, mix));
    const float x = std::round((width - w) / 2);
    // Two pixels off the bottom, so the outline just outside the pill is not cut off.
    const float y = height - h - 2 + (1 - state.present) * 26;
    const float radius = h / 2;
    b.shapeOnScreen({x - 1, y - 1, w + 2, h + 2}, radius + 1, faded(theme::outlineVariant, alpha));
    b.shapeOnScreen({x, y, w, h}, radius, faded(theme::surface, alpha));

    // The card: an icon in a round tile, the title and a line under it.
    const float cardAlpha = alpha * clamp01(1 - mix * 2);
    if (cardAlpha > 0.002f) {
        const Rect tile{x + 10, y + (h - 44) / 2, 44, 44};
        b.shapeOnScreen(tile, 22,
                        faded(state.on ? theme::primaryContainer : theme::surfaceContainerHighest, cardAlpha));
        if (state.swatch) b.shapeOnScreen(tile, 22, faded(*state.swatch, cardAlpha));
        else b.label(tile, state.glyph,
                {theme::fontIcon, 22, 400,
                 faded(state.on ? theme::onPrimaryContainer : theme::onSurfaceVariant, cardAlpha), true});
        const float tx = tile.x + 44 + 12;
        const float tw = x + w - 12 - tx;
        TextStyle title = osdTitleStyle();
        title.color = faded(title.color, cardAlpha);
        TextStyle sub = osdSubtitleStyle();
        sub.color = faded(sub.color, cardAlpha);
        b.label({tx, y + 12, tw, 20}, state.title, title, 1.0f, true);
        b.label({tx, y + 33, tw, 17}, state.subtitle, sub, 1.0f, true);
    }

    // The bar: a track, a fill with the icon and the percentage, a handle at its end.
    const float barAlpha = alpha * clamp01(mix * 2 - 1);
    if (barAlpha > 0.002f) {
        const Rect inner{x + 4, y + 4, w - 8, h - 8};
        b.shapeOnScreen(inner, inner.height / 2, faded(theme::surfaceContainerHigh, barAlpha));
        const float level = clamp01(state.level);
        // The fill always holds the icon in a circle at its start and grows evenly from there, so every
        // step of the volume shows. Muted keeps the length of the volume it will come back to.
        const float minFill = inner.height;
        const float fillWidth = std::round(minFill + level * (inner.width - minFill));
        const Rect fill{inner.x, inner.y, fillWidth, inner.height};
        const float room = inner.x + inner.width - (fill.x + fill.width);
        // Near the end the handle fades and the fill's end rounds off like its start.
        const float ending = 1 - clamp01((room - 4) / 20);
        const float endRadius = lerp(6, fill.height / 2, ending);
        const theme::Color fillColor = state.muted ? theme::surfaceContainerHighest : theme::primary;
        const theme::Color ink = state.muted ? theme::onSurfaceVariant : theme::onPrimary;
        b.shapeOnScreen(fill, Radii{fill.height / 2, endRadius, endRadius, fill.height / 2},
                        faded(fillColor, barAlpha));
        b.label({fill.x + 4, fill.y, 28, fill.height}, state.glyph,
                {theme::fontIcon, 18, 400, faded(ink, barAlpha), true});
        const float handleAlpha = barAlpha * (1 - ending);
        const float handleX = fill.x + fill.width + 5;
        if (handleAlpha > 0.002f) {
            b.shapeOnScreen({handleX, inner.y + 5, 4, inner.height - 10}, 2,
                            faded(state.muted ? theme::outline : theme::primary, handleAlpha));
        }
        // The percentage sits in the fill when it fits there, otherwise on the track after the handle.
        const float textGuess = 10.0f * static_cast<float>(state.percent.size()) + 4;
        const bool inside = fill.width >= 34 + textGuess + 10;
        TextStyle percent = text(theme::weightBold, inside ? ink : theme::onSurfaceVariant, theme::textMd);
        percent.color = faded(percent.color, barAlpha);
        const float textX = inside ? fill.x + 34 : handleX + 4 + 10;
        b.label({textX, fill.y, std::max(0.0f, inside ? fill.width - 38 : inner.x + inner.width - 12 - textX),
                 fill.height},
                state.percent, percent, 1.0f, true);
        const float dotX = inner.x + inner.width - 16;
        const float busyTo = inside ? handleX + 4 : textX + textGuess;
        if (busyTo + 12 < dotX) {
            b.shapeOnScreen({dotX, inner.y + inner.height / 2 - 2.5f, 5, 5}, 2.5f,
                            faded(theme::onSurfaceVariant, barAlpha * 0.7f));
        }
    }
    return std::move(b.scene);
}

// ---- The wallpaper switcher ---------------------------------------------------

namespace {

constexpr float switchPad = 24;

// Everything is drawn at this scale, so the carousel fits narrower screens.
float switcherScale(float surfaceWidth) {
    return std::clamp((switcherPanelWidth(surfaceWidth) - 2 * switchPad) / 1400, 0.5f, 1.15f);
}

// Straight lines between the table's entries, so cards glide as the position moves.
float interpolate(const std::array<float, 5>& table, float distance) {
    const float a = std::min(std::abs(distance), static_cast<float>(table.size()) - 1.001f);
    const int i = static_cast<int>(std::floor(a));
    return table[i] + (table[i + 1] - table[i]) * (a - static_cast<float>(i));
}

}  // namespace

float switcherPanelWidth(float surfaceWidth) { return std::min(1500.0f, surfaceWidth - 32); }

float switcherPanelHeight(float surfaceWidth) {
    return std::round(300 * switcherScale(surfaceWidth) + 172);
}

Scene layoutSwitcher(float width, float height, const SwitcherState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;  // it always sits at the bottom of its surface
    Builder b{dummy, ui, height, {}};
    const float sc = switcherScale(width);
    const float panelW = switcherPanelWidth(width);
    const float panelH = switcherPanelHeight(width);
    const float present = state.slide;
    if (present <= 0.001f) return std::move(b.scene);
    const float alpha = clamp01(present * 1.5f);

    const float px = std::round((width - panelW) / 2);
    const float py = height - switcherMargin - panelH + (1 - present) * (panelH + 2 * switcherMargin);
    const Rect panel{px, py, panelW, panelH};
    b.shapeOnScreen({panel.x - 1, panel.y - 1, panel.width + 2, panel.height + 2}, theme::shapeXxl + 1,
                    faded(theme::outlineVariant, alpha));
    b.shapeOnScreen(panel, theme::shapeXxl, faded(theme::surface, alpha));
    b.scene.pills.push_back(panel);
    b.scene.popupPanels.push_back(panel);
    b.scene.hits.push_back({panel, {ControlKind::Panel}});

    // The carousel: the selected card big in the middle, the others smaller to each side.
    // Scaled so that two cards on each side fit inside the panel; the ones beyond fade out
    // before they would leave it.
    const float csc = std::min(sc, (panelW / 2 - 16) / 811.0f);
    const std::array<float, 5> widths = {420 * csc, 294 * csc, 186 * csc, 118 * csc, 118 * csc};
    const float gap = 14 * csc;
    std::array<float, 5> centres{};
    for (std::size_t k = 0; k + 1 < widths.size(); ++k)
        centres[k + 1] = centres[k] + widths[k] / 2 + gap + widths[k + 1] / 2;
    const std::array<float, 5> opacities = {1, 1, 0.85f, 0.5f, 0};
    const float carouselHeight = 300 * sc + 20;
    const float cy = py + 22 + carouselHeight / 2;
    const float middle = px + panelW / 2;

    std::vector<const SwitcherCard*> order;
    for (const SwitcherCard& card : state.cards) order.push_back(&card);
    std::ranges::sort(order, [&](const SwitcherCard* a, const SwitcherCard* c) {
        return std::abs(static_cast<float>(a->index) - state.position) >
               std::abs(static_cast<float>(c->index) - state.position);
    });
    for (const SwitcherCard* card : order) {
        const float d = static_cast<float>(card->index) - state.position;
        const float w = interpolate(widths, d);
        const float h = w * 0.625f;
        const float cx = middle + (d < 0 ? -1.0f : 1.0f) * interpolate(centres, d);
        // Fully inside the panel or not at all.
        const float room = panelW / 2 - 16 - (std::abs(cx - middle) + w / 2);
        const float cardAlpha = interpolate(opacities, d) * alpha * clamp01(room / (w * 0.5f));
        if (cardAlpha < 0.01f) continue;
        const Rect rect{cx - w / 2, cy - h / 2, w, h};
        const float radius = theme::shapeLg;
        const float near = clamp01(1 - std::abs(d) * 2);  // 1 for the one in the middle
        if (near > 0.01f) {
            const float grow = 4 * near;
            b.shapeOnScreen({rect.x - grow, rect.y - grow, rect.width + 2 * grow, rect.height + 2 * grow},
                            radius + grow, faded(theme::primary, near * alpha));
        }
        b.shapeOnScreen(rect, radius, faded(theme::surfaceContainerHigh, cardAlpha));
        if (card->thumbnail) b.scene.pictures.push_back({rect, radius, card->thumbnail, cardAlpha});
        const Control control{ControlKind::WallCard, std::to_string(card->index)};
        if (cardAlpha > 0.3f) b.scene.hits.push_back({rect, control});
        b.layer = &b.scene.top;
        const float hover = ui.hoverAmount(control);
        if (hover > 0.01f)
            b.shapeOnScreen(rect, radius, faded(theme::onSurface, 0.12f * hover * cardAlpha));
        if (card->active && w > 150 * sc) {
            const Rect tick{rect.x + rect.width - 38, rect.y + 10, 28, 28};
            b.shapeOnScreen(tick, 14, faded(theme::primary, cardAlpha));
            b.label(tick, theme::glyphCheck, iconSized(theme::onPrimary, 18), cardAlpha);
        }
        b.layer = nullptr;
    }

    // The name of the selected picture, and what is known about it.
    const float nameY = py + 22 + carouselHeight + 2;
    const float textWidth = panelW - 2 * switchPad;
    std::string title = state.name, detail = state.detail;
    if (state.count == 0) {
        title = state.total == 0 ? "No wallpapers found" : "Nothing matches";
        detail = state.total == 0 ? "Put pictures in " + state.folder : "Try another search";
    }
    b.label({px + switchPad, nameY, textWidth, 26}, title,
            text(theme::weightBold, theme::onSurface, 20), alpha);
    b.label({px + switchPad, nameY + 28, textWidth, 18}, detail,
            text(theme::weightText, theme::onSurfaceVariant), alpha);

    // The bottom row: the search field, the target monitor and the shuffle button.
    const float rowY = py + panelH - 20 - 48;
    float right = px + panelW - switchPad;
    const Control shuffle{ControlKind::WallShuffle};
    const Rect shuffleRect{right - 48, rowY, 48, 48};
    b.buttonOnScreen(shuffle, shuffleRect, b.pressedRadius(shuffle, 24, theme::shapeSm),
                     faded(theme::primaryContainer, alpha), theme::onPrimaryContainer);
    b.label(shuffleRect, theme::glyphShuffle, iconSized(theme::onPrimaryContainer, 20), alpha);
    right -= 48 + 12;
    for (std::size_t i = state.chips.size(); i-- > 0;) {
        const SwitcherChip& chip = state.chips[i];
        const float chipWidth = chip.id == "all" ? 124.0f : 104.0f;
        const Rect rect{right - chipWidth, rowY + 4, chipWidth, 40};
        const Control control{ControlKind::WallTarget, chip.id};
        const theme::Color fill = chip.on ? theme::primaryContainer : theme::surfaceContainerHigh;
        const theme::Color ink = chip.on ? theme::onPrimaryContainer : theme::onSurfaceVariant;
        b.buttonOnScreen(control, rect, b.pressedRadius(control, 20, theme::shapeSm),
                         faded(fill, alpha), ink);
        b.label({rect.x + 8, rect.y, rect.width - 16, rect.height}, chip.label,
                text(theme::weightBold, ink, theme::textMd), alpha);
        right -= chipWidth + 8;
    }
    if (!state.chips.empty()) right += 8 - 4;  // a little more room before the field
    const Rect field{px + switchPad, rowY, std::max(120.0f, right - 8 - (px + switchPad)), 48};
    b.shapeOnScreen({field.x - 2, field.y - 2, field.width + 4, field.height + 4}, 26,
                    faded(theme::primary, alpha));
    b.shapeOnScreen(field, 24, faded(theme::surfaceContainerHigh, alpha));
    b.scene.hits.push_back({field, {ControlKind::WallSearch}});
    b.label({field.x + 14, field.y, 24, field.height}, glyphScan,
            iconSized(theme::onSurfaceVariant, 18), alpha);
    const Rect inside{field.x + 44, field.y, field.width - 60, field.height};
    if (state.query.empty()) {
        b.label(inside, "Search wallpapers", text(theme::weightText, theme::onSurfaceVariant, 16), alpha,
                true);
    } else {
        if (state.selectToX > 0) {
            // Everything selected: a lit band behind the text, and no cursor.
            b.shapeOnScreen({inside.x - 2, field.y + 11, std::min(state.selectToX, inside.width) + 4, field.height - 22}, 4,
                            faded(theme::primary, 0.45f * alpha));
            b.label(inside, state.query, switcherQueryStyle(), alpha, true);
        } else {
            b.label(inside, state.query + "\u258F", switcherQueryStyle(), alpha, true);
        }
    }
    return std::move(b.scene);
}


// ---- The overview -------------------------------------------------------------------

namespace {

constexpr float overviewGap = 24;
constexpr float overviewTitleHeight = 44;
constexpr float overviewAspect = 0.64f;  // a preview's height over its width
constexpr float overviewSearchHeight = 52;
constexpr float overviewSearchBottom = 56;
constexpr float overviewSide = 80;       // room kept to each side of the grid
constexpr float overviewTileSpacing = 16;

// How many characters a title has, wide ones counting double: for a pill that fits its text.
float titleWidthGuess(const std::string& title, float perLetter) {
    float width = 0;
    for (const unsigned char c : title) {
        if ((c & 0xc0) == 0x80) continue;
        width += c < 0x80 ? perLetter : perLetter * 1.7f;
    }
    return width;
}

}  // namespace

Rect OverviewGrid::frame(int index, float scroll) const {
    const int column = index % columns, row = index / columns;
    return {firstX + static_cast<float>(column) * (cardWidth + gap),
            firstY + static_cast<float>(row) * (cardHeight + titleHeight + gap) - scroll, cardWidth, cardHeight};
}

float overviewTileWidth(float surfaceWidth, int tiles) {
    const float room = surfaceWidth - 2 * overviewSide - overviewTileSpacing * static_cast<float>(std::max(0, tiles - 1));
    return std::clamp(std::floor(room / static_cast<float>(std::max(1, tiles))), 72.0f, 148.0f);
}

// bar-new's Overview.qml: as many columns as give the largest windows, never larger than the
// setting; too many for the room and they stay readable while the grid scrolls.
OverviewGrid overviewGrid(float width, float height, int count, float maxCardPercent, bool barAtBottom) {
    OverviewGrid grid;
    grid.gap = overviewGap;
    grid.titleHeight = overviewTitleHeight;
    grid.stripY = barAtBottom ? 28.0f : static_cast<float>(theme::barHeight + theme::barMargin) - 10;
    grid.searchY = height - overviewSearchBottom - overviewSearchHeight;
    const float top = grid.stripY + overviewTileLabel + overviewTileHeight + 24;
    const float bottom = grid.searchY - 24;
    grid.area = {overviewSide, top, std::max(100.0f, width - 2 * overviewSide), std::max(100.0f, bottom - top)};

    const int n = std::max(1, count);
    const float widest = width * maxCardPercent / 100;
    int bestColumns = 1;
    float best = 0;
    for (int c = 1; c <= n; ++c) {
        const int rows = (n + c - 1) / c;
        const float byWidth = (grid.area.width - static_cast<float>(c - 1) * grid.gap) / static_cast<float>(c);
        const float byHeight = ((grid.area.height - static_cast<float>(rows - 1) * grid.gap) / static_cast<float>(rows) -
                                grid.titleHeight) / overviewAspect;
        const float cw = std::min({byWidth, byHeight, widest});
        if (cw > best + 0.5f) {
            best = cw;
            bestColumns = c;
        }
    }
    if (best < 220) {
        bestColumns = std::max(1, static_cast<int>(std::floor((grid.area.width + grid.gap) / (220 + grid.gap))));
        best = 220;
    }
    grid.columns = std::max(1, std::min(bestColumns, n));
    grid.cardWidth = std::round(best);
    grid.cardHeight = std::round(grid.cardWidth * overviewAspect);
    const int rows = (n + grid.columns - 1) / grid.columns;
    grid.contentHeight = static_cast<float>(rows) * (grid.cardHeight + grid.titleHeight + grid.gap) - grid.gap;
    const float gridWidth = static_cast<float>(grid.columns) * (grid.cardWidth + grid.gap) - grid.gap;
    grid.firstX = std::round((width - gridWidth) / 2);
    grid.firstY = grid.contentHeight <= grid.area.height
                      ? std::round(grid.area.y + (grid.area.height - grid.contentHeight) / 2)
                      : grid.area.y;
    return grid;
}

Scene layoutOverview(float width, float height, const OverviewState& state, const Interaction& ui,
                     bool barAtBottom) {
    (void)barAtBottom;
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float present = clamp01(state.present);
    if (present <= 0.001f) return std::move(b.scene);
    const float alpha = present;

    // ---- The search field, and the chip for the monitors ----
    {
        const float fieldWidth = 440;
        const Rect field{std::round((width - fieldWidth) / 2), height - overviewSearchBottom - overviewSearchHeight,
                         fieldWidth, overviewSearchHeight};
        const bool typed = !state.query.empty();
        b.shapeOnScreen({field.x - 1, field.y - 1, field.width + 2, field.height + 2}, 27,
                        faded(typed ? theme::primary : theme::outlineVariant, alpha));
        b.shapeOnScreen(field, 26, faded(theme::surfaceContainerHigh, alpha));
        b.scene.hits.push_back({field, {ControlKind::OverviewSearch}});
        b.label({field.x + 14, field.y, 24, field.height}, glyphScan, iconSized(theme::onSurfaceVariant, 18), alpha);
        const Rect inside{field.x + 44, field.y, field.width - 60, field.height};
        if (typed) {
            b.label(inside, state.query, overviewQueryStyle(), alpha, true);
            // The cursor is a line of its own, so it adds no space between the letters.
            if (state.selectToX > state.selectFromX) {
                const float to = std::min(state.selectToX, inside.width);
                b.shapeOnScreen({inside.x + state.selectFromX, field.y + 13, std::max(0.0f, to - state.selectFromX), field.height - 26},
                                4, faded(theme::primary, 0.45f * alpha));
            } else if (state.caretX <= inside.width) {
                b.shapeOnScreen({inside.x + state.caretX, field.y + (field.height - 22) / 2, 1.0f, 22}, 0.0f,
                                faded(theme::onSurface, alpha));
            }
        } else {
            b.label(inside, "Search windows", text(theme::weightText, theme::onSurfaceVariant, 16), alpha * 0.8f, true);
            b.shapeOnScreen({inside.x, field.y + (field.height - 22) / 2, 1.0f, 22}, 0.0f, faded(theme::onSurface, alpha));
        }
        if (state.chip) {
            const float chipWidth = state.monitorOnly ? 124.0f : 128.0f;
            const Rect rect{field.x + field.width + 12, field.y + 6, chipWidth, 40};
            const Control control{ControlKind::OverviewChip};
            const theme::Color fill = state.monitorOnly ? theme::primaryContainer : theme::surfaceContainerHigh;
            const theme::Color ink = state.monitorOnly ? theme::onPrimaryContainer : theme::onSurfaceVariant;
            b.buttonOnScreen(control, rect, b.pressedRadius(control, 20, theme::shapeSm), faded(fill, alpha), ink);
            b.label({rect.x + 8, rect.y, rect.width - 16, rect.height},
                    state.monitorOnly ? "This monitor" : "All monitors", text(theme::weightBold, ink, 14), alpha);
        }
    }

    // ---- The workspace strip ----
    {
        const int count = static_cast<int>(state.tiles.size());
        const float tileWidth = overviewTileWidth(width, count);
        const float total = static_cast<float>(count) * tileWidth + overviewTileSpacing * static_cast<float>(std::max(0, count - 1));
        const float left = std::round((width - total) / 2);
        for (int i = 0; i < count; ++i) {
            const OverviewTile& tile = state.tiles[static_cast<std::size_t>(i)];
            const float x = left + static_cast<float>(i) * (tileWidth + overviewTileSpacing);
            const Control control{ControlKind::OverviewSpace, std::to_string(i)};
            const float hover = ui.hoverAmount(control);

            const float pillWidth = std::clamp(titleWidthGuess(tile.label, 7.4f) + 26, 60.0f, tileWidth);
            const Rect pill{std::round(x + (tileWidth - pillWidth) / 2), state.stripY, pillWidth, 26};
            b.shapeOnScreen(pill, theme::shapeFull,
                            faded(tile.selected ? theme::surfaceContainerHigh : theme::surface, tile.selected ? alpha : alpha * 0.55f));
            b.label({pill.x + 4, pill.y, pill.width - 8, pill.height}, tile.label,
                    text(theme::weightBold, tile.selected ? theme::onSurface : theme::onSurfaceVariant, 13), alpha);

            // A tile grows a little when a window is held over it.
            const float grow = 0.06f * tile.drop;
            Rect glass{x - tileWidth * grow / 2, state.stripY + overviewTileLabel - overviewTileHeight * grow / 2,
                       tileWidth * (1 + grow), overviewTileHeight * (1 + grow)};
            const float ring = tile.drop > 0.5f ? 3.0f : (tile.selected ? 2.0f : 1.0f);
            const theme::Color ringColor = tile.drop > 0.5f ? theme::onSurface : (tile.selected ? theme::primary : theme::outlineVariant);
            b.shapeOnScreen({glass.x - ring, glass.y - ring, glass.width + 2 * ring, glass.height + 2 * ring},
                            theme::shapeLg + ring, faded(ringColor, alpha));
            b.shapeOnScreen(glass, theme::shapeLg, faded(theme::surfaceContainerLow, alpha * 0.92f));
            if (hover > 0.01f) b.shapeOnScreen(glass, theme::shapeLg, faded(theme::onSurface, 0.07f * hover * alpha));
            b.scene.hits.push_back({glass, control});

            if (!tile.minis.empty()) {
                // The workspace as a picture: its windows where they sit on the monitor.
                const float boxMaxWidth = glass.width - 12, boxMaxHeight = glass.height - 12;
                const float boxWidth = tile.aspect > boxMaxWidth / boxMaxHeight ? boxMaxWidth : boxMaxHeight * tile.aspect;
                const float boxHeight = tile.aspect > boxMaxWidth / boxMaxHeight ? boxMaxWidth / tile.aspect : boxMaxHeight;
                const Rect box{glass.x + (glass.width - boxWidth) / 2, glass.y + (glass.height - boxHeight) / 2, boxWidth, boxHeight};
                for (const OverviewTile::Mini& mini : tile.minis) {
                    Rect r{box.x + mini.x * box.width, box.y + mini.y * box.height, mini.width * box.width,
                           mini.height * box.height};
                    // Kept inside the monitor's picture.
                    const float x2 = std::min(r.x + r.width, box.x + box.width), y2 = std::min(r.y + r.height, box.y + box.height);
                    r.x = std::max(r.x, box.x);
                    r.y = std::max(r.y, box.y);
                    r.width = x2 - r.x;
                    r.height = y2 - r.y;
                    if (r.width <= 0.5f || r.height <= 0.5f) continue;
                    b.shapeOnScreen({r.x - 1, r.y - 1, r.width + 2, r.height + 2}, 4, faded(theme::outline, alpha * 0.55f));
                    b.shapeOnScreen(r, 3, faded(theme::surfaceContainerHighest, alpha));
                    if (mini.image) b.scene.pictures.push_back({r, 3, mini.image, alpha, true});
                }
            } else {
                const int blocks = tile.all ? 4 : std::min(6, tile.windows);
                const int columns = tile.all ? 2 : std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<float>(blocks)))));
                const bool few = tile.all || tile.windows <= 2;
                const float bw = tile.all ? 44.0f : (few ? 44.0f : 30.0f), bh = tile.all ? 22.0f : (few ? 30.0f : 22.0f);
                const int rows = (blocks + columns - 1) / columns;
                const float gridW = static_cast<float>(columns) * bw + static_cast<float>(columns - 1) * 6;
                const float gridH = static_cast<float>(rows) * bh + static_cast<float>(rows - 1) * 6;
                for (int k = 0; k < blocks; ++k) {
                    const Rect r{glass.x + (glass.width - gridW) / 2 + static_cast<float>(k % columns) * (bw + 6),
                                 glass.y + (glass.height - gridH) / 2 + static_cast<float>(k / columns) * (bh + 6), bw, bh};
                    b.shapeOnScreen(r, 5, faded(tile.selected ? theme::onSurface : theme::onSurfaceVariant,
                                                alpha * (tile.selected ? 0.9f : 0.6f)));
                }
            }
        }
    }

    // ---- The windows ----
    const Rect clip{0, state.gridArea.y - 10, width, state.gridArea.height + 20};
    b.scene.listClip = clip;
    b.layer = &b.scene.list;
    for (const OverviewCard& card : state.cards) {
        const float visible = clamp01(card.present) * alpha;
        if (visible < 0.01f) continue;
        const float grow = lerp(0.92f, 1.0f, clamp01(card.selected)) * lerp(0.94f, 1.0f, clamp01(card.present));
        const float cx = card.frame.x + card.frame.width / 2, cy = card.frame.y + card.frame.height / 2;
        const Rect box{cx - card.frame.width * grow / 2, cy - card.frame.height * grow / 2, card.frame.width * grow,
                       card.frame.height * grow};
        const float rowBottom = card.frame.y + card.frame.height + state.titleHeight;
        if (rowBottom < clip.y || card.frame.y > clip.y + clip.height) continue;
        const float opacity = card.dragged ? visible * 0.35f : visible;
        const bool selected = card.selected > 0.5f;

        // A window is its picture alone, with no frame around it: the selection shows in the
        // title below and in the card growing. Without a picture there is a plain card to stand on.
        Rect face = box;
        if (card.shot) {
            const float room = box.width, roomHeight = box.height;
            const float w = card.aspect > room / roomHeight ? room : roomHeight * card.aspect;
            const float h = card.aspect > room / roomHeight ? room / card.aspect : roomHeight;
            face = {std::round(box.x + (box.width - w) / 2), std::round(box.y + (box.height - h) / 2), std::round(w),
                    std::round(h)};
            b.scene.list.pictures.push_back({face, theme::shapeLg, card.shot, opacity, true});
        } else {
            b.shapeOnScreen(box, theme::shapeLg, faded(theme::surfaceContainer, opacity * 0.85f));
        }

        if (card.shot) {
            // drawn above
        } else if (card.icon) {
            const float size = std::min(72.0f * grow, std::min(box.width, box.height) * 0.5f);
            b.scene.list.pictures.push_back({{box.x + (box.width - size) / 2, box.y + (box.height - size) / 2, size, size},
                                             0.0f, card.icon, opacity, false});
        } else {
            std::string letter = "?";
            const std::string& source = card.appId.empty() ? card.title : card.appId;
            if (!source.empty()) {
                std::size_t end = 1;
                while (end < source.size() && (static_cast<unsigned char>(source[end]) & 0xc0) == 0x80) ++end;
                letter = source.substr(0, end);
                if (letter.size() == 1) letter[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(letter[0])));
            }
            b.label(box, letter, text(theme::weightBold, theme::onSurfaceVariant, 56), opacity);
        }

        // Under the preview: its title, which stands out on the selected window.
        const std::string& title = card.title.empty() ? card.appId : card.title;
        const float pillWidth = std::min(card.frame.width, titleWidthGuess(title, 8.2f) + 28);
        const Rect pill{std::round(cx - pillWidth / 2), card.frame.y + card.frame.height + 8, pillWidth, 30};
        if (selected) b.shapeOnScreen(pill, theme::shapeFull, faded(theme::surfaceContainerHigh, visible));
        b.label({card.frame.x, pill.y, card.frame.width, pill.height}, title,
                text(theme::weightBold, selected ? theme::onSurface : theme::onSurfaceVariant, 14),
                visible * (selected ? 1.0f : 0.75f));

        // Only the part inside the room takes the pointer.
        const float hitTop = std::max(face.y, clip.y), hitBottom = std::min(face.y + face.height, clip.y + clip.height);
        if (hitBottom > hitTop) {
            b.scene.hits.push_back({{face.x, hitTop, face.width, hitBottom - hitTop}, {ControlKind::OverviewCard, card.address}});
        }
        // The cross for closing it, on the selected one, once it is wholly in view.
        if (selected && !state.dragging && !card.dragged) {
            const Rect cross{face.x + face.width - 32 - 10, face.y + 10, 32, 32};
            if (cross.y >= clip.y && cross.y + cross.height <= clip.y + clip.height) {
                const Control control{ControlKind::OverviewClose, card.address};
                const float hover = ui.hoverAmount(control);
                b.scene.top.shapes.push_back({cross, theme::shapeFull,
                                              faded(theme::mix(theme::surface, theme::error, hover), visible * 0.9f)});
                b.scene.top.labels.push_back({cross, "×",
                                              text(theme::weightBold, theme::mix(theme::onSurface, theme::onError, hover), 22),
                                              visible, false});
                b.scene.hits.push_back({cross, control});
            }
        }
    }
    b.layer = nullptr;

    if (state.cards.empty() && !state.empty.empty()) {
        b.label({state.gridArea.x, state.gridArea.y, state.gridArea.width, state.gridArea.height}, state.empty,
                text(theme::weightBold, theme::onSurfaceVariant, 20), alpha);
    }

    // ---- The window being dragged to a workspace ----
    if (state.dragging) {
        b.layer = &b.scene.status;
        const float w = 220, h = std::clamp(w / state.dragAspect, 90.0f, 180.0f);
        const Rect ghost{state.dragX - w / 2, state.dragY - h / 2, w, h};
        b.shapeOnScreen({ghost.x - 2, ghost.y - 2, ghost.width + 4, ghost.height + 4}, theme::shapeLg + 2, faded(theme::primary, 0.95f));
        b.shapeOnScreen(ghost, theme::shapeLg, faded(theme::primaryContainer, 0.95f));
        if (state.dragShot) {
            const float room = w - 8, roomHeight = h - 8;
            const float pw = state.dragAspect > room / roomHeight ? room : roomHeight * state.dragAspect;
            const float ph = state.dragAspect > room / roomHeight ? room / state.dragAspect : roomHeight;
            b.scene.status.pictures.push_back({{ghost.x + (w - pw) / 2, ghost.y + (h - ph) / 2, pw, ph}, 10, state.dragShot, 0.92f, true});
        }
        const float pillWidth = std::min(w + 40, titleWidthGuess(state.dragTitle, 7.8f) + 28);
        const Rect pill{ghost.x + (w - pillWidth) / 2, ghost.y + h + 8, pillWidth, 28};
        b.shapeOnScreen(pill, theme::shapeFull, faded(theme::primaryContainer, 0.95f));
        b.label(pill, state.dragTitle, text(theme::weightBold, theme::onPrimaryContainer, 13), 1.0f);
        b.layer = nullptr;
    }
    return std::move(b.scene);
}

// ---- The capture overlay ------------------------------------------------------------

namespace {

constexpr const char* glyphCamera = "\U000F0100";
constexpr const char* glyphSelection = "\U000F0489";
constexpr const char* glyphMonitor = "\U000F0379";
constexpr const char* glyphWindowMax = "\U000F08C6";
constexpr const char* glyphTimer = "\U000F13AB";
constexpr const char* glyphVolume = "\U000F057E";
constexpr const char* glyphMic = "\U000F036C";
constexpr const char* glyphPen = "\U000F03EB";
constexpr const char* glyphArrow = "\U000F005C";
constexpr const char* glyphBox = "\U000F0763";
constexpr const char* glyphMarker = "\U000F0E31";
constexpr const char* glyphBlur = "\U000F00B5";
constexpr const char* glyphPixelate = "\U000F013A";
constexpr const char* glyphRedo = "\U000F044E";
constexpr const char* glyphUndo = "\U000F054C";
constexpr const char* glyphDraw = "\U000F0F49";
constexpr const char* glyphOcr = "\U000F113D";
constexpr const char* glyphScroll = "\U000F084F";
constexpr const char* glyphRecord = "\U000F044A";
constexpr const char* glyphStop = "\U000F04DB";
constexpr const char* glyphCopy = "\U000F018F";
constexpr const char* glyphSave = "\U000F0193";
constexpr const char* glyphHistory = "\U000F02DA";
constexpr const char* glyphFolder = "\U000F024B";
constexpr const char* glyphTrash = "\U000F01B4";
constexpr const char* glyphOpen = "\U000F03CC";
constexpr const char* glyphMovie = "\U000F0381";

struct CaptureBar {
    Rect bar{};
    Rect kind{};
    Rect mode[3]{};
    Rect delay{}, copy{}, save{}, mark{}, ocr{}, scroll{}, go{}, recents{};
    float separators[3] = {0, 0, 0};  // x of the dividers
};

CaptureBar captureBarLayout(float width, float height, bool record) {
    constexpr float pad = 10, buttonHeight = 44, gap = 4;
    CaptureBar l;
    float x = pad;
    l.kind = {x, 0, 112, buttonHeight};
    x += 112 + gap + 6;
    l.separators[2] = x;
    x += 10;
    for (int i = 0; i < 3; ++i) {
        l.mode[i] = {x, 0, i == 1 ? 108.0f : 98.0f, buttonHeight};
        x += l.mode[i].width + gap;
    }
    x += 6;
    l.separators[0] = x;
    x += 10;
    l.delay = {x, 0, 108, buttonHeight};
    x += 108 + gap;
    const float second = record ? 92 : 82;
    l.copy = {x, 0, second, buttonHeight};
    x += second + gap;
    l.save = {x, 0, second, buttonHeight};
    x += second + gap;
    if (!record) {
        l.mark = {x, 0, 82, buttonHeight};
        x += 82 + gap;
        l.ocr = {x, 0, 80, buttonHeight};
        x += 80 + gap;
        l.scroll = {x, 0, 84, buttonHeight};
        x += 84 + gap;
    }
    x += 6;
    l.separators[1] = x;
    x += 10;
    l.go = {x, 0, 124, buttonHeight};
    x += 124 + gap;
    l.recents = {x, 0, buttonHeight, buttonHeight};
    x += buttonHeight + pad;
    const float barWidth = x;
    const float left = std::round((width - barWidth) / 2);
    const float top = height - 28 - captureBarHeight;
    l.bar = {left, top, barWidth, captureBarHeight};
    const auto place = [&](Rect& r) {
        r.x += left;
        r.y = top + (captureBarHeight - buttonHeight) / 2;
    };
    for (Rect& r : l.mode) place(r);
    for (Rect* r : {&l.kind, &l.delay, &l.copy, &l.save, &l.mark, &l.ocr, &l.scroll, &l.go, &l.recents}) place(*r);
    l.separators[0] += left;
    l.separators[1] += left;
    l.separators[2] += left;
    return l;
}

}  // namespace

Rect captureBarRect(float width, float height) { return captureBarLayout(width, height, false).bar; }

Scene layoutCapture(float width, float height, const CaptureState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float alpha = clamp01(state.present);
    if (alpha <= 0.001f) return std::move(b.scene);
    const theme::Color black{0, 0, 0, 1};

    // ---- The dimming, and the frame around what will be captured ----
    const float dim = 0.5f * alpha;
    if (!state.hasSelection) {
        b.shapeOnScreen({0, 0, width, height}, 0.0f, faded(black, dim));
    } else {
        const Rect r = state.selection;
        b.shapeOnScreen({0, 0, width, std::max(0.0f, r.y)}, 0.0f, faded(black, dim));
        b.shapeOnScreen({0, r.y + r.height, width, std::max(0.0f, height - (r.y + r.height))}, 0.0f, faded(black, dim));
        b.shapeOnScreen({0, r.y, std::max(0.0f, r.x), r.height}, 0.0f, faded(black, dim));
        b.shapeOnScreen({r.x + r.width, r.y, std::max(0.0f, width - (r.x + r.width)), r.height}, 0.0f, faded(black, dim));
        constexpr float line = 2;
        const theme::Color edge = faded(theme::primary, alpha);
        b.shapeOnScreen({r.x - line, r.y - line, r.width + 2 * line, line}, 0.0f, edge);
        b.shapeOnScreen({r.x - line, r.y + r.height, r.width + 2 * line, line}, 0.0f, edge);
        b.shapeOnScreen({r.x - line, r.y, line, r.height}, 0.0f, edge);
        b.shapeOnScreen({r.x + r.width, r.y, line, r.height}, 0.0f, edge);
        if (state.handles) {
            const float xs[3] = {r.x, r.x + r.width / 2, r.x + r.width};
            const float ys[3] = {r.y, r.y + r.height / 2, r.y + r.height};
            for (int iy = 0; iy < 3; ++iy)
                for (int ix = 0; ix < 3; ++ix) {
                    if (ix == 1 && iy == 1) continue;
                    b.shapeOnScreen({xs[ix] - 6, ys[iy] - 6, 12, 12}, 6, faded(theme::onPrimary, alpha));
                    b.shapeOnScreen({xs[ix] - 4, ys[iy] - 4, 8, 8}, 4, edge);
                }
        }
        // How big it is, and which window.
        std::string size = std::format("{} × {}", static_cast<int>(std::lround(state.areaWidth)),
                                       static_cast<int>(std::lround(state.areaHeight)));
        if (!state.windowTitle.empty()) size = state.windowTitle + "   " + size;
        const float pillWidth = std::min(width - 16, titleWidthGuess(size, 7.6f) + 24);
        float py = r.y - 36;
        if (py < 8) py = r.y + 8;
        const float px = std::clamp(r.x, 8.0f, std::max(8.0f, width - pillWidth - 8));
        const Rect pill{px, py, pillWidth, 28};
        b.shapeOnScreen(pill, theme::shapeFull, faded(theme::surfaceContainer, 0.95f * alpha));
        b.label(pill, size, text(theme::weightBold, theme::onSurface, 12), alpha);
    }
    if (!state.note.empty()) {
        const float w = std::min(width - 32, titleWidthGuess(state.note, 8.4f) + 40);
        const Rect pill{(width - w) / 2, height / 2 - 20, w, 40};
        b.shapeOnScreen(pill, theme::shapeFull, faded(theme::surfaceContainer, 0.95f * alpha));
        b.label(pill, state.note, text(theme::weightBold, theme::onSurface, 15), alpha);
    }

    // ---- What was drawn on it ----
    {
        const auto dot = [&](float x, float y, float radius, theme::Color color) {
            b.shapeOnScreen({x - radius, y - radius, 2 * radius, 2 * radius}, radius, color);
        };
        const auto line = [&](std::pair<float, float> a, std::pair<float, float> z, float w, theme::Color color) {
            const float dx = z.first - a.first, dy = z.second - a.second;
            const float length = std::sqrt(dx * dx + dy * dy);
            const int steps = std::max(1, static_cast<int>(std::ceil(length / (w * 0.5f))));
            for (int i = 0; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                dot(a.first + dx * t, a.second + dy * t, w / 2, color);
            }
        };
        for (const CaptureMark& mark : state.marks) {
            if (mark.points.empty() || captureMarkBrush(mark.tool)) continue;  // brushes change the picture itself
            const theme::Color color = faded(captureMarkColors[std::clamp(mark.color, 0, captureMarkColorCount - 1)], alpha);
            const float w = captureMarkWidth(mark.tool, mark.size);
            const auto first = mark.points.front();
            const auto last = mark.points.back();
            switch (mark.tool) {
                case CaptureMark::Pen:
                    if (mark.points.size() == 1) dot(first.first, first.second, w / 2, color);
                    for (std::size_t i = 1; i < mark.points.size(); ++i) line(mark.points[i - 1], mark.points[i], w, color);
                    break;
                case CaptureMark::Arrow: {
                    line(first, last, w, color);
                    const float dx = first.first - last.first, dy = first.second - last.second;
                    const float length = std::sqrt(dx * dx + dy * dy);
                    if (length < 1) break;
                    const float head = std::min(std::max(26.0f, w * 4), length * 0.5f);
                    const float angle = std::atan2(dy, dx);
                    for (const float turn : {0.5f, -0.5f})
                        line(last, {last.first + head * std::cos(angle + turn), last.second + head * std::sin(angle + turn)}, w, color);
                    break;
                }
                case CaptureMark::Box: {
                    const float x0 = std::min(first.first, last.first), x1 = std::max(first.first, last.first);
                    const float y0 = std::min(first.second, last.second), y1 = std::max(first.second, last.second);
                    const float t = w;
                    b.shapeOnScreen({x0 - t / 2, y0 - t / 2, x1 - x0 + t, t}, 0.0f, color);
                    b.shapeOnScreen({x0 - t / 2, y1 - t / 2, x1 - x0 + t, t}, 0.0f, color);
                    b.shapeOnScreen({x0 - t / 2, y0 - t / 2, t, y1 - y0 + t}, 0.0f, color);
                    b.shapeOnScreen({x1 - t / 2, y0 - t / 2, t, y1 - y0 + t}, 0.0f, color);
                    break;
                }
                case CaptureMark::Highlight: {
                    const float x0 = std::min(first.first, last.first), x1 = std::max(first.first, last.first);
                    const float y0 = std::min(first.second, last.second), y1 = std::max(first.second, last.second);
                    b.shapeOnScreen({x0, y0, x1 - x0, y1 - y0}, 0.0f, faded(captureMarkColors[std::clamp(mark.color, 0, captureMarkColorCount - 1)], 0.38f * alpha));
                    break;
                }
                default: break;
            }
        }
        // The brush under the pointer: as wide as the stroke it would make. The blur and pixelate
        // brushes leave no colour, so theirs is a light ring.
        if (state.brush && state.markUp && captureMarkSized(state.markTool)) {
            const float w = std::max(4.0f, captureMarkWidth(state.markTool, state.markSize));
            if (captureMarkBrush(state.markTool)) {
                const int steps = std::max(16, static_cast<int>(w * 1.6f));
                for (int i = 0; i < steps; ++i) {
                    const float angle = 6.2831853f * static_cast<float>(i) / static_cast<float>(steps);
                    dot(state.brushX + w / 2 * std::cos(angle), state.brushY + w / 2 * std::sin(angle), 1.25f,
                        faded(theme::Color{1, 1, 1, 1}, 0.85f * alpha));
                }
                b.shapeOnScreen({state.brushX - w / 2, state.brushY - w / 2, w, w}, w / 2, faded(theme::Color{1, 1, 1, 1}, 0.12f * alpha));
            } else {
                dot(state.brushX, state.brushY, w / 2, faded(captureMarkColors[std::clamp(state.markColor, 0, captureMarkColorCount - 1)], 0.55f * alpha));
            }
        }
    }

    // ---- The recent captures ----
    const CaptureBar bar = captureBarLayout(width, height, state.record);
    if (state.recentsOpen) {
        constexpr float cardW = 176, cardH = 132, gap = 10, pad = 12;
        const int shown = static_cast<int>(std::min<std::size_t>(state.recents.size(), 6));
        const float panelW = shown > 0 ? pad * 2 + shown * cardW + (shown - 1) * gap : 320;
        const Rect panel{std::round((width - panelW) / 2), bar.bar.y - 12 - (cardH + 2 * pad), panelW, cardH + 2 * pad};
        b.shapeOnScreen({panel.x - 1, panel.y - 1, panel.width + 2, panel.height + 2}, theme::shapeXl + 1,
                        faded(theme::outlineVariant, alpha));
        b.shapeOnScreen(panel, theme::shapeXl, faded(theme::surface, alpha));
        b.scene.hits.push_back({panel, {ControlKind::Panel}});
        if (shown == 0) {
            b.label(panel, "No captures yet", text(theme::weightText, theme::onSurfaceVariant, 15), alpha);
        }
        for (int i = 0; i < shown; ++i) {
            const CaptureRecent& item = state.recents[static_cast<std::size_t>(i)];
            const Rect card{panel.x + pad + i * (cardW + gap), panel.y + pad, cardW, cardH};
            const Control open{ControlKind::CaptureRecent, std::to_string(i)};
            b.buttonOnScreen(open, card, theme::shapeLg, faded(theme::surfaceContainerHigh, alpha), theme::onSurface);
            const Rect pic{card.x + 6, card.y + 6, card.width - 12, card.height - 12 - 22};
            if (item.thumbnail) {
                b.scene.pictures.push_back({pic, 10, item.thumbnail, alpha, true});
            } else {
                b.shapeOnScreen(pic, 10, faded(theme::surfaceContainerHighest, alpha));
                b.label(pic, item.video ? glyphMovie : glyphHistory, iconSized(theme::outline, 28), alpha);
            }
            b.label({card.x + 10, card.y + card.height - 26, card.width - 20, 20}, item.name,
                    text(theme::weightText, theme::onSurfaceVariant, 11), alpha, true);
            if (state.hoveredRecent == i) {
                // Open, copy, show in the folder, delete: small buttons over the corner of the picture.
                const char* glyphs[4] = {glyphOpen, glyphCopy, glyphFolder, glyphTrash};
                const ControlKind kinds[4] = {ControlKind::CaptureRecentOpen, ControlKind::CaptureRecentCopy,
                                              ControlKind::CaptureRecentFolder, ControlKind::CaptureRecentDelete};
                for (int k = 0; k < 4; ++k) {
                    const Rect cell{pic.x + pic.width - 4 - (4 - k) * 30, pic.y + 4, 28, 28};
                    const Control control{kinds[k], std::to_string(i)};
                    const bool danger = k == 3;
                    b.buttonOnScreen(control, cell, 14,
                                     faded(danger ? theme::errorContainer : theme::surfaceContainerHighest, 0.96f * alpha),
                                     danger ? theme::onErrorContainer : theme::onSurface);
                    b.label(cell, glyphs[k], iconSized(danger ? theme::onErrorContainer : theme::onSurface, 15), alpha);
                }
            }
        }
    }

    // ---- The drawing tools ----
    if (state.markUp && !state.record && !state.recentsOpen) {
        constexpr float pad = 8, button = 40, gap = 4, swatch = 30, sizeCell = 30;
        const float panelW = pad + captureMarkTools * (button + gap) + 13 + captureMarkSizes * (sizeCell + gap) + 13 +
                             captureMarkColorCount * (swatch + gap) + 13 + 2 * button + gap + pad;
        const Rect panel{std::round((width - panelW) / 2), bar.bar.y - 10 - (button + 2 * pad), panelW, button + 2 * pad};
        b.shapeOnScreen({panel.x - 1, panel.y - 1, panel.width + 2, panel.height + 2}, theme::shapeXl + 1,
                        faded(theme::outlineVariant, alpha));
        b.shapeOnScreen(panel, theme::shapeXl, faded(theme::surface, alpha));
        b.scene.hits.push_back({panel, {ControlKind::Panel}});
        float x = panel.x + pad;
        const float top = panel.y + pad;
        const auto separator = [&] {
            x += 4;
            b.shapeOnScreen({x, panel.y + 12, 1, panel.height - 24}, 0.0f, faded(theme::outlineVariant, alpha));
            x += 9;
        };
        const char* tools[captureMarkTools] = {glyphPen, glyphArrow, glyphBox, glyphMarker, glyphBlur, glyphPixelate};
        const char* toolIds[captureMarkTools] = {"pen", "arrow", "box", "highlight", "blur", "pixelate"};
        for (int i = 0; i < captureMarkTools; ++i) {
            const bool on = state.markTool == i;
            const Rect r{x, top, button, button};
            const theme::Color content = on ? theme::onPrimaryContainer : theme::onSurfaceVariant;
            b.buttonOnScreen({ControlKind::MarkTool, toolIds[i]}, r, 20,
                             faded(on ? theme::primaryContainer : theme::Color{0, 0, 0, 0}, alpha), content);
            b.label(r, tools[i], iconSized(content, 20), alpha);
            x += button + gap;
        }
        separator();
        // The widths: a dot for each, as big as the line it makes (the brushes' scaled down to fit).
        const bool sized = captureMarkSized(state.markTool);
        for (int i = 0; i < captureMarkSizes; ++i) {
            const bool on = sized && state.markSize == i;
            const Rect r{x, top + (button - sizeCell) / 2, sizeCell, sizeCell};
            const theme::Color content = !sized ? theme::outlineVariant : on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
            b.buttonOnScreen({ControlKind::MarkSize, std::to_string(i)}, r, sizeCell / 2,
                             faded(on ? theme::secondaryContainer : theme::Color{0, 0, 0, 0}, alpha), content);
            const float d = 4.0f + 4.0f * static_cast<float>(i);
            b.shapeOnScreen({r.x + (sizeCell - d) / 2, r.y + (sizeCell - d) / 2, d, d}, d / 2, faded(content, alpha));
            x += sizeCell + gap;
        }
        separator();
        // The brushes take no colour.
        const float swatchAlpha = captureMarkBrush(state.markTool) ? 0.35f : 1.0f;
        for (int i = 0; i < captureMarkColorCount; ++i) {
            const bool on = state.markColor == i;
            const Rect r{x, top + (button - swatch) / 2, swatch, swatch};
            b.buttonOnScreen({ControlKind::MarkColor, std::to_string(i)}, r, swatch / 2,
                             faded(on ? theme::onSurface : theme::Color{0, 0, 0, 0}, swatchAlpha * alpha), theme::onSurface);
            // A dark colour gets a thin light edge, or it disappears into the panel.
            const theme::Color c = captureMarkColors[i];
            if (c.r + c.g + c.b < 0.3f)
                b.shapeOnScreen({r.x + 3, r.y + 3, swatch - 6, swatch - 6}, (swatch - 6) / 2, faded(theme::outline, swatchAlpha * alpha));
            b.shapeOnScreen({r.x + 4, r.y + 4, swatch - 8, swatch - 8}, (swatch - 8) / 2, faded(c, swatchAlpha * alpha));
            x += swatch + gap;
        }
        separator();
        const Rect undo{x, top, button, button};
        const bool can = !state.marks.empty();
        const theme::Color undoContent = can ? theme::onSurface : theme::outline;
        b.buttonOnScreen({ControlKind::MarkUndo}, undo, 20, faded(theme::Color{0, 0, 0, 0}, alpha), undoContent);
        b.label(undo, glyphUndo, iconSized(undoContent, 20), alpha);
        const Rect redo{x + button + gap, top, button, button};
        const theme::Color redoContent = state.canRedo ? theme::onSurface : theme::outline;
        b.buttonOnScreen({ControlKind::MarkRedo}, redo, 20, faded(theme::Color{0, 0, 0, 0}, alpha), redoContent);
        b.label(redo, glyphRedo, iconSized(redoContent, 20), alpha);
    }

    // ---- The bar ----
    b.shapeOnScreen({bar.bar.x - 1, bar.bar.y - 1, bar.bar.width + 2, bar.bar.height + 2}, theme::shapeXl + 1,
                    faded(theme::outlineVariant, alpha));
    b.shapeOnScreen(bar.bar, theme::shapeXl, faded(theme::surface, alpha));
    b.scene.pills.push_back(bar.bar);
    b.scene.hits.push_back({bar.bar, {ControlKind::Panel}});
    const char* ids[3] = {"region", "window", "screen"};
    const char* names[3] = {"Region", "Window", "Screen"};
    const char* glyphs[3] = {glyphSelection, glyphWindowMax, glyphMonitor};
    for (int i = 0; i < 3; ++i) {
        const bool on = state.mode == ids[i];
        const Control control{ControlKind::CaptureMode, ids[i]};
        const theme::Color fill = on ? theme::primaryContainer : theme::Color{0, 0, 0, 0};
        const theme::Color content = on ? theme::onPrimaryContainer : theme::onSurfaceVariant;
        b.buttonOnScreen(control, bar.mode[i], 22, faded(fill, alpha), content);
        const Rect& r = bar.mode[i];
        b.label({r.x + 10, r.y, 28, r.height}, glyphs[i], iconSized(content, 20), alpha);
        b.label({r.x + 40, r.y, r.width - 48, r.height}, names[i], text(theme::weightBold, content, 14), alpha, true);
    }
    for (float x : bar.separators)
        b.shapeOnScreen({x, bar.bar.y + 14, 1, bar.bar.height - 28}, 0.0f, faded(theme::outlineVariant, alpha));
    const auto chip = [&](const Rect& r, ControlKind kind, const char* glyph, const std::string& label, bool on) {
        const Control control{kind};
        const theme::Color fill = on ? theme::secondaryContainer : theme::Color{0, 0, 0, 0};
        const theme::Color content = on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        b.buttonOnScreen(control, r, 22, faded(fill, alpha), content);
        b.label({r.x + 10, r.y, 26, r.height}, glyph, iconSized(content, 18), alpha);
        b.label({r.x + 38, r.y, r.width - 44, r.height}, label, text(theme::weightBold, content, 13), alpha, true);
    };
    chip(bar.delay, ControlKind::CaptureDelay, glyphTimer, state.delay > 0 ? std::format("{} s", state.delay) : "No delay",
         state.delay > 0);
    if (state.record) {
        chip(bar.copy, ControlKind::CaptureAudioDesktop, glyphVolume, "Sound", state.audioDesktop);
        chip(bar.save, ControlKind::CaptureAudioMic, glyphMic, "Mic", state.audioMic);
    } else {
        chip(bar.copy, ControlKind::CaptureCopy, glyphCopy, "Copy", state.copy);
        chip(bar.save, ControlKind::CaptureSave, glyphSave, "Save", state.save);
    }
    if (!state.record) {
        chip(bar.mark, ControlKind::CaptureMark, glyphDraw, "Mark", state.markUp);
        chip(bar.ocr, ControlKind::CaptureOcr, glyphOcr, "Text", false);
        chip(bar.scroll, ControlKind::CaptureScroll, glyphScroll, "Scroll", false);
    }
    {
        // Shot or Record: one button that shows what it is now and flips on a click.
        const Control kindControl{ControlKind::CaptureKind};
        b.buttonOnScreen(kindControl, bar.kind, 22, faded(theme::tertiaryContainer, alpha), theme::onTertiaryContainer);
        b.label({bar.kind.x + 10, bar.kind.y, 28, bar.kind.height}, state.record ? glyphMovie : glyphCamera,
                iconSized(theme::onTertiaryContainer, 20), alpha);
        b.label({bar.kind.x + 40, bar.kind.y, bar.kind.width - 48, bar.kind.height}, state.record ? "Record" : "Shot",
                text(theme::weightBold, theme::onTertiaryContainer, 14), alpha, true);
    }
    const Control go{ControlKind::CaptureGo};
    const theme::Color goFill = state.record ? theme::error : theme::primary;
    const theme::Color goContent = state.record ? theme::onError : theme::onPrimary;
    b.buttonOnScreen(go, bar.go, 22, faded(goFill, alpha), goContent);
    b.label({bar.go.x + 12, bar.go.y, 28, bar.go.height}, !state.record ? glyphCamera : state.recording ? glyphStop : glyphRecord,
            iconSized(goContent, 20), alpha);
    b.label({bar.go.x + 44, bar.go.y, bar.go.width - 52, bar.go.height}, 
            !state.record ? "Capture" : state.recording ? "Stop" : "Start",
            text(theme::weightBold, goContent, 14), alpha, true);
    const Control recents{ControlKind::CaptureRecents};
    b.buttonOnScreen(recents, bar.recents, 22,
                     faded(state.recentsOpen ? theme::secondaryContainer : theme::Color{0, 0, 0, 0}, alpha),
                     state.recentsOpen ? theme::onSecondaryContainer : theme::onSurfaceVariant);
    b.label(bar.recents, glyphHistory,
            iconSized(state.recentsOpen ? theme::onSecondaryContainer : theme::onSurfaceVariant, 20), alpha);
    return std::move(b.scene);
}

Scene layoutScroll(float width, float height, const ScrollState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const Rect& r = state.area;
    // The dimming and the frame keep a pixel away from the area, or they would be in its picture.
    constexpr float away = 1, line = 2;
    const float x0 = r.x - away, y0 = r.y - away, x1 = r.x + r.width + away, y1 = r.y + r.height + away;
    const auto shape = [&](const Rect& rect, theme::Color color) {
        if (rect.width > 0 && rect.height > 0) b.shapeOnScreen(rect, 0.0f, color);
    };
    const theme::Color dim{0, 0, 0, 0.5f};
    shape({0, 0, width, y0}, dim);
    shape({0, y1, width, height - y1}, dim);
    shape({0, y0, x0, y1 - y0}, dim);
    shape({x1, y0, width - x1, y1 - y0}, dim);
    const theme::Color edge = state.bad ? theme::error : theme::primary;
    shape({x0 - line, y0 - line, x1 - x0 + 2 * line, line}, edge);
    shape({x0 - line, y1, x1 - x0 + 2 * line, line}, edge);
    shape({x0 - line, y0, line, y1 - y0}, edge);
    shape({x1, y0, line, y1 - y0}, edge);
    if (state.hidden) return std::move(b.scene);

    const Rect& bar = state.bar;
    b.shapeOnScreen({bar.x - 1, bar.y - 1, bar.width + 2, bar.height + 2}, bar.height / 2 + 1, theme::outlineVariant);
    b.shapeOnScreen(bar, bar.height / 2, theme::surface);
    b.scene.hits.push_back({bar, {ControlKind::Panel}});
    float end = bar.x + bar.width - 8;
    const float top = bar.y + 8, tall = bar.height - 16;
    const Rect leave{end - tall, top, tall, tall};
    b.buttonOnScreen({ControlKind::ScrollCancel}, leave, tall / 2, theme::surfaceContainerHighest, theme::onSurface);
    b.label(leave, "\U000F0156", iconSized(theme::onSurface, 18));
    end = leave.x - 6;
    const Rect done{end - 88, top, 88, tall};
    b.buttonOnScreen({ControlKind::ScrollDone}, done, tall / 2, theme::primary, theme::onPrimary);
    b.label(done, "Done", text(theme::weightBold, theme::onPrimary, 14));
    end = done.x - 6;
    if (state.canAuto) {
        const Rect self{end - 88, top, 88, tall};
        const theme::Color fill = state.running ? theme::secondaryContainer : theme::surfaceContainerHighest;
        const theme::Color content = state.running ? theme::onSecondaryContainer : theme::onSurface;
        b.buttonOnScreen({ControlKind::ScrollAuto}, self, tall / 2, fill, content);
        b.label({self.x + 10, self.y, 24, self.height}, state.running ? "\U000F03E4" : "\U000F040A", iconSized(content, 18));
        b.label({self.x + 38, self.y, self.width - 44, self.height}, state.running ? "Stop" : "Auto", text(theme::weightBold, content, 14), 1.0f, true);
        end = self.x - 6;
    }
    const theme::Color ink = state.bad ? theme::error : theme::primary;
    b.label({bar.x + 14, bar.y, 28, bar.height}, glyphScroll, iconSized(ink, 22));
    const float left = bar.x + 52;
    b.label({left, bar.y + 9, end - left - 4, 20}, state.words, text(theme::weightBold, state.bad ? theme::error : theme::onSurface, 13), 1.0f, true);
    b.label({left, bar.y + 28, end - left - 4, 18}, std::format("{} \u00d7 {}", state.pictureWidth, state.pictureHeight),
            text(theme::weightText, theme::onSurfaceVariant, theme::textSm), 1.0f, true);
    return std::move(b.scene);
}

// ---- The launcher -------------------------------------------------------------------

float launcherRowHeightOf(const LauncherRow& row) {
    return launcherRowHeight + (row.section.empty() ? 0.0f : launcherSectionHeight);
}

float launcherRowTop(const std::vector<LauncherRow>& rows, int index) {
    float top = 0;
    for (int i = 0; i < index && i < static_cast<int>(rows.size()); ++i)
        top += launcherRowHeightOf(rows[static_cast<std::size_t>(i)]);
    return top;
}

float launcherContentHeight(const std::vector<LauncherRow>& rows, bool footer) {
    return launcherRowTop(rows, static_cast<int>(rows.size())) + (footer ? launcherFooterHeight : 0.0f);
}

// bar-new's launcher/Launcher.qml: a panel in the middle with a search bar and the rows under it.
Scene layoutLauncher(float width, float height, const LauncherState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float present = state.present;
    if (present <= 0.001f) return std::move(b.scene);
    const float alpha = clamp01(present * 1.5f);
    const float lift = (1 - clamp01(present)) * 14;  // it settles down into place
    constexpr float pad = 16;

    const Rect panel{std::round((width - launcherPanelWidth) / 2), std::round((height - launcherPanelHeight) / 2 + lift),
                     launcherPanelWidth, launcherPanelHeight};
    b.shapeOnScreen({panel.x - 1, panel.y - 1, panel.width + 2, panel.height + 2}, theme::shapeXxl + 1,
                    faded(theme::outlineVariant, alpha));
    b.shapeOnScreen(panel, theme::shapeXxl, faded(theme::surface, alpha));
    b.scene.pills.push_back(panel);
    b.scene.popupPanels.push_back(panel);
    b.scene.hits.push_back({panel, {ControlKind::Panel}});

    // The search bar: always focused, so it has the primary border.
    const Rect field{panel.x + pad, panel.y + pad, panel.width - 2 * pad, 52};
    b.shapeOnScreen(field, 26, faded(theme::primary, alpha));
    b.shapeOnScreen({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 24,
                    faded(theme::surfaceContainerHighest, alpha));
    b.label({field.x + 8, field.y, 40, field.height}, "\U000F0349", iconSized(theme::primary, 20), alpha);
    const bool typed = !state.query.empty();
    const float textLeft = field.x + 8 + 40 + 2;
    const float textRight = field.x + field.width - (typed ? 8 + 36 + 8 : 16);
    const Rect inside{textLeft, field.y, textRight - textLeft, field.height};
    if (typed) {
        b.label(inside, state.query, launcherQueryStyle(), alpha, true);
        // The cursor is a line of its own, so it adds no space between the letters.
        if (state.selectToX > state.selectFromX) {
            const float to = std::min(state.selectToX, inside.width);
            b.shapeOnScreen({inside.x + state.selectFromX, field.y + 13, std::max(0.0f, to - state.selectFromX), field.height - 26},
                            4, faded(theme::primary, 0.45f * alpha));
        } else if (state.caretShown && state.caretX <= inside.width) {
            b.shapeOnScreen({inside.x + state.caretX, field.y + (field.height - 22) / 2, 1.0f, 22}, 0.0f,
                            faded(theme::onSurface, alpha));
        }
        const Rect clear{field.x + field.width - 8 - 36, field.y + 8, 36, 36};
        const Control control{ControlKind::LauncherClear};
        const float tint = clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control));
        if (tint > 0.01f) b.shapeOnScreen(clear, 18, faded(theme::onSurfaceVariant, tint * alpha));
        b.scene.hits.push_back({clear, control});
        b.label(clear, "\U000F0156", iconSized(theme::onSurfaceVariant, 16), alpha);
    } else {
        b.label(inside, "Search apps and windows, calculate, or type :shortcuts to see all the pages",
                text(theme::weightText, theme::onSurfaceVariant, 17), alpha, true);
    }

    // The list, clipped to its own area.
    const Rect area{panel.x + pad, panel.y + launcherListTop,
                    state.preview ? launcherPreviewListWidth : panel.width - 2 * pad, launcherListHeight};
    b.scene.listClip = area;
    if (state.rows.empty()) {
        b.label({area.x, area.y + area.height / 2 - 52, area.width, 44}, "\U000F0349", iconSized(theme::outline, 36), alpha);
        b.label({area.x, area.y + area.height / 2 - 4, area.width, 24}, state.empty,
                text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha);
    }
    // Beside the list: what the selected clipboard entry holds, and facts about it.
    if (state.preview) {
        const LauncherPreview& shown = *state.preview;
        const float paneX = area.x + area.width + 12;
        const Rect pane{paneX, area.y, panel.x + panel.width - pad - paneX, area.height};
        b.shapeOnScreen(pane, theme::shapeXl, faded(theme::surfaceContainer, alpha));
        const float rows = static_cast<float>(shown.info.size());
        const float infoHeight = rows > 0 ? rows * 20 + (rows - 1) * 8 : 0.0f;
        const float infoTop = pane.y + pane.height - 14 - infoHeight;
        const float boxHeight = std::max(40.0f, infoTop - 24 - (pane.y + 14));
        const Rect box{pane.x + 14, pane.y + 14, pane.width - 28, boxHeight};
        if (shown.image) {
            if (shown.picture) {
                const float w = static_cast<float>(shown.picture->size);
                const float h = static_cast<float>(shown.picture->height > 0 ? shown.picture->height : shown.picture->size);
                const float scale = std::min({box.width / w, box.height / h, 2.0f});
                const Rect fit{std::round(box.x + (box.width - w * scale) / 2), std::round(box.y + (box.height - h * scale) / 2),
                               std::round(w * scale), std::round(h * scale)};
                b.scene.pictures.push_back({fit, 8.0f, shown.picture, alpha, false});
            } else {
                b.label(box, shown.loading ? "Loading…" : "No preview",
                        text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha);
            }
        } else {
            constexpr float lineHeight = 18;
            TextStyle style = text(theme::weightText, theme::onSurface, 13);
            style.family = "monospace";
            style.top = true;
            style.maxLines = std::max(1, static_cast<int>(box.height / lineHeight));
            b.label({box.x, box.y, box.width, static_cast<float>(style.maxLines) * lineHeight}, shown.text, style, alpha, true);
        }
        b.shapeOnScreen({pane.x, infoTop - 12, pane.width, 1}, 0.0f, faded(theme::outlineVariant, alpha));
        float iy = infoTop;
        for (const auto& [name, value] : shown.info) {
            b.label({pane.x + 16, iy, 96, 20}, name, text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);
            b.label({pane.x + 16 + 104, iy, pane.width - 32 - 104, 20}, value,
                    text(theme::weightText, theme::onSurface, theme::textMd), alpha, true);
            iy += 28;
        }
    }
    b.layer = &b.scene.list;
    float y = area.y - state.scroll;
    for (std::size_t i = 0; i < state.rows.size(); ++i) {
        const LauncherRow& row = state.rows[i];
        const float full = launcherRowHeightOf(row);
        if (y + full < area.y || y > area.y + area.height) {
            y += full;
            continue;
        }
        if (!row.section.empty()) {
            b.label({area.x + 14, y + 6 - 1, area.width - 28, 18}, row.section,
                    text(theme::weightBold, theme::primary, theme::textSm), alpha, true);
        }
        const Rect card{area.x, y + (row.section.empty() ? 0.0f : launcherSectionHeight), area.width, launcherRowHeight};
        const bool selected = static_cast<int>(i) == state.selected;
        const Control control{ControlKind::LauncherRow, std::to_string(i)};
        if (selected) b.shapeOnScreen(card, theme::shapeXl, faded(theme::secondaryContainer, alpha));
        const float feedback = clamp01(0.06f * ui.hoverAmount(control) + 0.06f * ui.pressAmount(control));
        if (feedback > 0.005f)
            b.shapeOnScreen(card, theme::shapeXl,
                            faded(selected ? theme::onSecondaryContainer : theme::onSurface, feedback * alpha));
        // Only the part of the row inside the list takes the pointer.
        const float hitTop = std::max(card.y, area.y), hitBottom = std::min(card.y + card.height, area.y + area.height);
        if (hitBottom > hitTop) b.scene.hits.push_back({{card.x, hitTop, card.width, hitBottom - hitTop}, control});

        const Rect tile{card.x + 12, card.y + 10, 36, 36};
        const bool tertiary = row.kind != LauncherRow::Kind::App;
        if (row.setting.present) {
            // A setting has no picture: its name leads.
        } else if (row.icon) {
            b.scene.list.pictures.push_back({tile, row.cover ? 12.0f : 0.0f, row.icon, alpha, row.cover});
        } else {
            b.shapeOnScreen(tile, 12, faded(tertiary ? theme::tertiaryContainer : theme::primaryContainer, alpha));
            const theme::Color ink = tertiary ? theme::onTertiaryContainer : theme::onPrimaryContainer;
            if (row.swatch) {
                b.shapeOnScreen(tile, 12, faded(theme::outline, alpha));
                b.shapeOnScreen({tile.x + 1, tile.y + 1, tile.width - 2, tile.height - 2}, 11, faded(*row.swatch, alpha));
            } else if (row.kind == LauncherRow::Kind::Emoji) {
                // The emoji in its own colours (from the emoji font), a symbol in the tile's.
                b.label(tile, row.glyph, iconSized(ink, 22), alpha);
            } else if (!row.glyph.empty() && row.kind != LauncherRow::Kind::App) {
                b.label(tile, row.glyph, iconSized(ink, 20), alpha);
            } else {
                std::string letter = row.title.empty() ? std::string{} : row.title.substr(0, 1);
                // A multi-byte first letter is kept whole.
                for (std::size_t k = 1; k < row.title.size() && (static_cast<unsigned char>(row.title[k]) & 0xC0) == 0x80; ++k)
                    letter += row.title[k];
                if (letter.size() == 1) letter[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(letter[0])));
                b.label(tile, letter, text(theme::weightBold, ink, 18), alpha);
            }
        }
        float textRightEdge = card.x + card.width - 16;
        if (row.setting.present) {
            const LauncherRow::Setting& set = row.setting;
            const auto press = [&](const Rect& rect, const char* what, const std::string& glyph, bool enabled) {
                const Control control{ControlKind::LauncherSetting, std::to_string(i) + ":" + what};
                const float tint = enabled ? clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control)) : 0.0f;
                if (tint > 0.01f) b.shapeOnScreen(rect, rect.height / 2, faded(theme::onSurface, tint * alpha));
                if (enabled && rect.y >= area.y && rect.y + rect.height <= area.y + area.height) b.scene.hits.push_back({rect, control});
                b.label(rect, glyph, iconSized(enabled ? theme::onSurfaceVariant : theme::outlineVariant, 18), alpha);
            };
            float right = card.x + card.width - 14;
            if (set.toggle) {
                const Rect track{right - 52, card.y + 14, 52, 28};
                const Control control{ControlKind::LauncherSetting, std::to_string(i) + ":toggle"};
                b.shapeOnScreen(track, 14, faded(set.on ? theme::primary : theme::surfaceContainerHighest, alpha));
                if (!set.on) b.shapeOnScreen({track.x + 2, track.y + 2, track.width - 4, track.height - 4}, 12, faded(theme::surfaceContainerHighest, alpha));
                const float knob = set.on ? 22.0f : 16.0f;
                const float knobX = set.on ? track.x + track.width - 4 - knob : track.x + 6;
                b.shapeOnScreen({knobX, track.y + (track.height - knob) / 2, knob, knob}, knob / 2,
                                faded(set.on ? theme::onPrimary : theme::outline, alpha));
                const float tint = clamp01(0.08f * ui.hoverAmount(control) + 0.08f * ui.pressAmount(control));
                if (tint > 0.01f) b.shapeOnScreen(track, 14, faded(theme::onSurface, tint * alpha));
                if (track.y >= area.y && track.y + track.height <= area.y + area.height) b.scene.hits.push_back({track, control});
                right = track.x - 8;
            } else {
                // The value is a button: click it to type a number, or to pick from the menu.
                const Control edit{ControlKind::LauncherSetting, std::to_string(i) + ":edit"};
                const auto field = [&](const Rect& box, bool chevron) {
                    const float tint = clamp01(theme::hoverLayer * ui.hoverAmount(edit) + theme::pressLayer * ui.pressAmount(edit));
                    if (set.editing) b.shapeOnScreen({box.x - 2, box.y - 2, box.width + 4, box.height + 4}, 18, faded(theme::primary, alpha));
                    b.shapeOnScreen(box, 16, faded(theme::surfaceContainerHighest, alpha));
                    if (tint > 0.01f && !set.editing) b.shapeOnScreen(box, 16, faded(theme::onSurface, tint * alpha));
                    if (box.y >= area.y && box.y + box.height <= area.y + area.height) b.scene.hits.push_back({box, edit});
                    const theme::Color ink = set.editing || set.changed ? theme::primary : theme::onSurface;
                    const Rect text_{box.x + (chevron ? 14.0f : 0.0f), box.y, box.width - (chevron ? 46.0f : 0.0f), box.height};
                    b.label(text_, set.value, text(theme::weightBold, ink, theme::textMd), alpha, chevron);
                    if (chevron) b.label({box.x + box.width - 30, box.y, 24, box.height}, "\U000F0140", iconSized(theme::onSurfaceVariant, 18), alpha);
                    if (set.editing && set.caret) {
                        b.shapeOnScreen({text_.x + text_.width / 2 + set.editWidth / 2 + 1, box.y + 7, 1.5f, box.height - 14}, 0.75f,
                                        faded(theme::primary, alpha));
                    }
                };
                if (set.choice) {
                    const Rect box{right - 230, card.y + 12, 230, 32};
                    field(box, true);
                    right = box.x - 8;
                } else {
                    const Rect plus{right - 32, card.y + 12, 32, 32};
                    press(plus, "plus", "\U000F0415", set.canRaise);
                    const Rect box{plus.x - 4 - 112, card.y + 12, 112, 32};
                    field(box, false);
                    const Rect minus{box.x - 4 - 32, card.y + 12, 32, 32};
                    press(minus, "minus", "\U000F0374", set.canLower);
                    right = minus.x - 8;
                }
            }
            if (set.changed) {
                const Rect undo{right - 32, card.y + 12, 32, 32};
                press(undo, "reset", "\U000F054D", true);
                right = undo.x - 4;
            }
            textRightEdge = right - 8;
        }
        if (row.favorite) {
            b.label({card.x + card.width - 12 - 24, card.y + 16, 24, 24}, "\U000F04CE", iconSized(theme::tertiary, 18), alpha);
            textRightEdge = card.x + card.width - 12 - 24 - 16;
        }
        const theme::Color ink = selected ? theme::onSecondaryContainer : theme::onSurface;
        const theme::Color soft = selected ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        const float textX = row.setting.present ? card.x + 20 : tile.x + tile.width + 14;
        const bool calc = row.kind == LauncherRow::Kind::Calc;
        const int titleSize = calc ? 20 : theme::textLg;
        if (row.subtitle.empty()) {
            b.label({textX, card.y, textRightEdge - textX, card.height}, row.title,
                    text(calc ? theme::weightBold : theme::weightText, ink, titleSize), alpha, true);
        } else {
            // Two lines, centred as a block: the title 21 high, the subtitle 16, one apart.
            b.label({textX, card.y + 9, textRightEdge - textX, 21}, row.title,
                    text(calc ? theme::weightBold : theme::weightText, ink, titleSize), alpha, true);
            b.label({textX, card.y + 31, textRightEdge - textX, 16}, row.subtitle,
                    text(theme::weightText, soft, theme::textSm), alpha * 0.8f, true);
        }
        y += full;
    }
    if (!state.footer.empty()) {
        b.label({area.x, y, area.width, launcherFooterHeight}, state.footer,
                text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha * 0.7f);
    }

    // The right-click menu, over everything.
    b.layer = &b.scene.top;
    if (!state.menu.empty()) {
        constexpr float item = 40, inset = 6;
        const float menuWidth = state.menuWidth;
        const float menuHeight = static_cast<float>(state.menu.size()) * item + 2 * inset;
        const float mx = std::clamp(state.menuX, panel.x + 8, panel.x + panel.width - menuWidth - 8);
        const float my = std::clamp(state.menuY, panel.y + 8, panel.y + panel.height - menuHeight - 8);
        const Rect card{mx, my, menuWidth, menuHeight};
        b.shapeOnScreen({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeLg + 1,
                        faded(theme::outlineVariant, alpha));
        b.shapeOnScreen(card, theme::shapeLg, faded(theme::surfaceContainerHigh, alpha));
        b.scene.hits.push_back({card, {ControlKind::Panel}});
        float iy = card.y + inset;
        for (const LauncherMenuItem& entry : state.menu) {
            const Rect rect{card.x + inset, iy, card.width - 2 * inset, item};
            const Control control{ControlKind::LauncherMenuItem, entry.id};
            const float feedback = clamp01(0.08f * ui.hoverAmount(control) + 0.06f * ui.pressAmount(control));
            if (feedback > 0.005f) b.shapeOnScreen(rect, theme::shapeMd, faded(theme::onSurface, feedback * alpha));
            b.scene.hits.push_back({rect, control});
            b.label({rect.x + 8, rect.y, 28, rect.height}, entry.glyph, iconSized(theme::onSurfaceVariant, 18), alpha);
            b.label({rect.x + 44, rect.y, rect.width - 52, rect.height}, entry.label,
                    text(theme::weightText, theme::onSurface, theme::textMd), alpha, true);
            iy += item;
        }
        b.scene.popupPanels.push_back(card);
    }
    b.layer = nullptr;
    return std::move(b.scene);
}

// The lock screen, laid out like bar-new's lock/LockSurface.qml (the numbers are taken from
// it): the clock, date and greeting on the left, status pills at the top right, a column of
// cards at the right (who is logging in, what is playing, what arrived) centred on the
// screen's height, and the session buttons in the bottom left corner.
// Who logs in, as a badge 72 across.
static void avatar(Builder& b, float cx, float cy, const std::string& user, float alpha) {
    // The avatar: two rounded squares, one turned by 45 degrees, make a soft scalloped
    // shape. Shapes cannot be rotated, so the turned one is stacked from thin strips.
    const theme::Color fill = faded(theme::primaryContainer, alpha);
    b.shapeOnScreen({cx - 28, cy - 28, 56, 56}, 18, fill);
    constexpr float half = 28, corner = 18;
    const float diagonal = (half - corner) * 1.41421356f;  // from the middle to a corner of the inner square
    for (float y = -(diagonal + corner); y < diagonal + corner; y += 1.0f) {
        float reach = 0;
        for (float py = -diagonal; py <= diagonal; py += 0.5f) {
            const float dy = y + 0.5f - py;
            if (std::abs(dy) >= corner) continue;
            reach = std::max(reach, (diagonal - std::abs(py)) + std::sqrt(corner * corner - dy * dy));
        }
        if (reach > 0.5f) b.shapeOnScreen({cx - reach, cy + y, reach * 2, 1.5f}, 0, fill);
    }
    std::string initials;
    for (std::size_t i = 0; i < user.size() && initials.size() < 2; ++i) {
        if ((static_cast<unsigned char>(user[i]) & 0xc0) == 0x80) continue;
        initials += static_cast<char>(std::toupper(static_cast<unsigned char>(user[i])));
    }
    b.label({cx - 36, cy - 36, 72, 72}, initials.empty() ? glyphAccount : initials,
            initials.empty() ? iconSized(theme::onPrimaryContainer, 32)
                             : text(theme::weightBold, theme::onPrimaryContainer, 22), alpha);
}

Scene layoutGreeter(float width, float height, const GreeterState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float alpha = clamp01(state.present * 1.3f), lift = (1 - clamp01(state.present)) * 24;
    constexpr float margin = 56, columnWidth = 420, gap = 14;
    const auto measure = [&](const std::string& content, const TextStyle& style) {
        return state.measure ? state.measure(content, style) : static_cast<float>(content.size()) * 7.0f;
    };
    // The wallpaper, then a veil that keeps everything readable over it.
    b.scene.shapes.push_back({{0, 0, width, height}, 0.0f, theme::surface});
    if (state.backdrop) b.scene.pictures.push_back({{0, 0, width, height}, 0, state.backdrop, state.fade, true});
    b.scene.hits.push_back({{0, 0, width, height}, {ControlKind::Panel}});
    b.layer = &b.scene.list;
    b.shapeOnScreen({0, 0, width, height}, 0, faded(theme::surface, 0.45f));

    // The clock, as on the lock screen.
    {
        const float size = std::min(height * 0.14f, 150.0f), line = 1.25f * size, inner = 2 * line - 0.36f * size;
        const float top = (height - (inner + 4 + 27.5f)) / 2 + lift, wide = std::max(200.0f, width * 0.4f);
        const auto row = [&](float centre, float tall, const std::string& content, const TextStyle& style) {
            b.label({margin, centre - tall / 2, wide, tall}, content, style, alpha, true);
        };
        row(top + line / 2 - 0.05f * size, line, state.hours, text(theme::weightBold, theme::onSurface, static_cast<int>(size)));
        row(top + (line - 0.36f * size) + line / 2 - 0.05f * size, line, state.minutes, text(theme::weightBold, theme::primary, static_cast<int>(size)));
        row(top + inner + 4 + 14, 27.5f, state.date, text(theme::weightText, theme::onSurface, 22));
    }

    // The card: who, a word about how it goes, and the field.
    const float x = std::round(std::max(margin / 2, width - margin - columnWidth));
    const bool hasNote = !state.note.empty();
    const float cardHeight = 20 + 72 + 8 + 32 + (hasNote ? 6 + 18 : 0) + 16 + 52 + 20, rowHeight = 52, powerHeight = 44;
    const float total = cardHeight + gap + rowHeight + gap + powerHeight;
    const Rect card{std::round(x + state.shake), std::round((height - total) / 2 + lift), columnWidth, cardHeight};
    b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.92f * alpha));
    avatar(b, card.x + columnWidth / 2, card.y + 20 + 36, state.user, alpha);

    // The name is a button that opens the list of people.
    const std::string name = state.user.empty() ? "Someone else" : state.user;
    const TextStyle nameStyle = text(theme::weightBold, theme::onSurface, 20);
    const float nameWidth = std::min(measure(name, nameStyle) + 2, columnWidth - 120);
    const Control who{ControlKind::GreeterAccounts};
    const Rect nameBox{card.x + (columnWidth - nameWidth - 56) / 2, card.y + 100, nameWidth + 56, 32};
    b.buttonOnScreen(who, nameBox, 16, faded(theme::surfaceContainerHighest, state.accountsOpen ? alpha : 0.0f), theme::onSurface);
    b.label({nameBox.x + 16, nameBox.y, nameWidth, 32}, name, nameStyle, alpha, true);
    b.label({nameBox.x + 16 + nameWidth + 6, nameBox.y, 20, 32}, state.accountsOpen ? "\U000F0143" : "\U000F0140", iconSized(theme::onSurfaceVariant, 18), alpha);
    if (hasNote)
        b.label({card.x + 20, nameBox.y + 32 + 6, columnWidth - 40, 18}, state.note,
                text(theme::weightText, state.bad ? theme::error : theme::onSurfaceVariant, theme::textMd), alpha);

    const Rect field{card.x + 20, card.y + cardHeight - 20 - 52, columnWidth - 40, 52};
    b.shapeOnScreen(field, 26, faded(state.bad ? theme::error : theme::primary, alpha));
    b.shapeOnScreen({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 24, faded(theme::surfaceContainerHighest, alpha));
    b.label({field.x + 8, field.y, 36, field.height}, !state.visible ? glyphLock : state.asksName ? glyphAccount : "\U000F0306", iconSized(theme::onSurfaceVariant, 18), alpha);
    constexpr float textLeft = 8 + 36 + 2;
    const float room = field.width - textLeft - 56 - (state.capsLock ? 48 : 0);
    if (state.typed == 0) {
        b.shapeOnScreen({field.x + textLeft, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
        b.label({field.x + textLeft + 4, field.y, room, field.height}, state.placeholder, text(theme::weightText, theme::onSurfaceVariant, 16), alpha, true);
    } else if (state.visible) {
        const TextStyle style = text(theme::weightText, theme::onSurface, 16);
        const float wide = std::min(measure(state.text, style), room);
        b.label({field.x + textLeft, field.y, room, field.height}, state.text, style, alpha, true);
        b.shapeOnScreen({field.x + textLeft + wide + 2, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
    } else {
        const int shown = std::min(state.typed, static_cast<int>(room / 15));
        for (int i = 0; i < shown; ++i)
            b.shapeOnScreen({field.x + textLeft + 1 + static_cast<float>(i) * 15, field.y + (field.height - 13) / 2, 13, 13}, 6.5f, faded(theme::onSurface, alpha));
    }
    const Rect submit{field.x + field.width - 6 - 40, field.y + 6, 40, 40};
    const Control go{ControlKind::LockSubmit};
    b.buttonOnScreen(go, submit, b.pressedRadius(go, 20, theme::shapeSm), faded(theme::primary, alpha), theme::onPrimary);
    b.label(submit, "\U000F0054", iconSized(theme::onPrimary, 20), alpha);
    if (state.capsLock) b.label({submit.x - 52, field.y, 48, field.height}, "CAPS", text(theme::weightBold, theme::tertiary, theme::textSm), alpha);

    // What is started.
    const Rect session{x, card.y + cardHeight + gap, columnWidth, rowHeight};
    const Control which{ControlKind::GreeterSessions};
    b.buttonOnScreen(which, session, b.pressedRadius(which, 26, theme::shapeMd), faded(theme::surfaceContainerHigh, 0.92f * alpha), theme::onSurface);
    b.label({session.x + 16, session.y, 24, rowHeight}, "\U000F0379", iconSized(theme::primary, 20), alpha);
    b.label({session.x + 50, session.y, 70, rowHeight}, "Session", text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);
    b.label({session.x + 120, session.y, columnWidth - 170, rowHeight}, state.session, text(theme::weightBold, theme::onSurface, theme::textMd), alpha, true);
    b.label({session.x + columnWidth - 42, session.y, 24, rowHeight}, state.sessionsOpen ? "\U000F0143" : "\U000F0140", iconSized(theme::onSurfaceVariant, 20), alpha);

    // The machine: the first click asks, the second does it.
    static const struct { const char *id, *glyph, *name, *ask; } machine[3] = {{"suspend", "\U000F04B2", "Sleep", "Sleep?"},
                                                                              {"reboot", "\U000F0709", "Restart", "Restart?"},
                                                                              {"poweroff", "\U000F0425", "Shut down", "Shut down?"}};
    const float third = (columnWidth - 2 * 4) / 3;
    for (int i = 0; i < 3; ++i) {
        const Rect rect{x + static_cast<float>(i) * (third + 4), session.y + rowHeight + gap, third, powerHeight};
        const Control control{ControlKind::PowerAction, machine[i].id};
        const float asked = clamp01(state.armed[static_cast<std::size_t>(i)]);
        const float outer = 22, near = lerp(8.0f, 22.0f, asked);
        const theme::Color fill = theme::mix(theme::surfaceContainerHigh, theme::errorContainer, asked);
        const theme::Color ink = asked > 0.5f ? theme::onErrorContainer : theme::onSurface;
        b.buttonOnScreen(control, rect, Radii{i == 0 ? outer : near, i == 2 ? outer : near, i == 2 ? outer : near, i == 0 ? outer : near}, faded(fill, lerp(0.92f, 1.0f, asked) * alpha), ink);
        const std::string label = asked > 0.5f ? machine[i].ask : machine[i].name;
        const TextStyle style = text(theme::weightBold, ink, theme::textMd);
        const float wide = measure(label, style) + 2, from = rect.x + (rect.width - wide - 24) / 2;
        b.label({from, rect.y, 18, powerHeight}, machine[i].glyph, iconSized(ink, 16), alpha);
        b.label({from + 24, rect.y, wide, powerHeight}, label, style, alpha, true);
    }
    if (state.preview)
        b.label({x, session.y + rowHeight + gap + powerHeight + 12, columnWidth, 18}, "Preview \u00b7 any password works, \u201cwrong\u201d does not \u00b7 Esc leaves",
                text(theme::weightText, theme::onSurface, theme::textSm), alpha);

    // The open list, over everything.
    if (!state.items.empty()) {
        b.layer = &b.scene.top;
        const int count = static_cast<int>(state.items.size()), shown = std::min(count, greeterRows);
        const float itemHeight = 42, pad = 6, tall = static_cast<float>(shown) * (itemHeight + 2) - 2 + 2 * pad;
        const float wide = state.accountsOpen ? 300.0f : columnWidth;
        Rect box{state.accountsOpen ? card.x + (columnWidth - wide) / 2 : x, state.accountsOpen ? nameBox.y + 36 : session.y + rowHeight + 6, wide, tall};
        if (box.y + tall > height - 12) box.y = std::max(12.0f, (state.accountsOpen ? nameBox.y : session.y) - 6 - tall);
        b.shapeOnScreen({box.x - 1, box.y - 1, box.width + 2, box.height + 2}, theme::shapeLg + 1, theme::outlineVariant);
        b.shapeOnScreen(box, theme::shapeLg, theme::surfaceContainerHighest);
        b.scene.hits.push_back({box, {ControlKind::Panel}});
        const int first = std::clamp(state.first, 0, count - shown);
        for (int i = 0; i < shown; ++i) {
            const int at = first + i;
            const Rect row{box.x + pad, box.y + pad + static_cast<float>(i) * (itemHeight + 2), box.width - 2 * pad - (count > shown ? 8 : 0), itemHeight};
            const Control control{ControlKind::GreeterItem, std::to_string(at)};
            const bool on = at == state.chosen, marked = at == state.cursor;
            const theme::Color ink = on ? theme::onSecondaryContainer : theme::onSurface;
            b.buttonOnScreen(control, row, theme::shapeMd, on ? theme::secondaryContainer : marked ? theme::mix(theme::surfaceContainerHighest, theme::onSurface, 0.1f) : theme::surfaceContainerHighest, ink);
            b.label({row.x + 14, row.y, row.width - 48, itemHeight}, state.items[static_cast<std::size_t>(at)], text(theme::weightBold, ink, theme::textMd), 1, true);
            if (on) b.label({row.x + row.width - 32, row.y, 20, itemHeight}, "\U000F012C", iconSized(ink, 16), 1);
        }
        if (count > shown) {
            const float track = tall - 2 * pad, thumb = track * static_cast<float>(shown) / static_cast<float>(count);
            b.shapeOnScreen({box.x + box.width - pad - 4, box.y + pad + (track - thumb) * static_cast<float>(first) / static_cast<float>(count - shown), 4, thumb}, 2, theme::outline);
        }
    }
    return b.scene;
}

Scene layoutLock(float width, float height, const LockState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float alpha = clamp01(state.present * 1.3f);
    const float lift = (1 - clamp01(state.present)) * 24;  // the contents rise into place
    constexpr float margin = 56;
    const auto measure = [&](const std::string& content, const TextStyle& style) {
        return state.measure ? state.measure(content, style) : static_cast<float>(content.size()) * 7.0f;
    };
    const auto utf8 = [](char32_t code) {
        std::string out;
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
        return out;
    };

    // The clock: hours over minutes, then the date and a greeting, the block centred on the
    // screen's height. A line of text is 1.25 times its size tall, and the two clock lines
    // overlap by 0.36 of it, as in bar-new.
    {
        const float size = std::min(height * 0.14f, 150.0f);
        const float line = 1.25f * size;
        const float inner = 2 * line - 0.36f * size;
        constexpr float dateHeight = 27.5f, greetingHeight = 20.0f;
        const float top = (height - (inner + 4 + dateHeight + greetingHeight)) / 2 + lift;
        const float boxWidth = std::max(200.0f, width * 0.4f);
        const auto row = [&](float centre, float boxHeight, const std::string& content, const TextStyle& style) {
            b.label({margin, centre - boxHeight / 2, boxWidth, boxHeight}, content, style, alpha, true);
        };
        // The digits sit a little above the middle of their line.
        row(top + line / 2 - 0.05f * size, line, state.hours,
            text(theme::weightBold, theme::onSurface, static_cast<int>(size)));
        row(top + (line - 0.36f * size) + line / 2 - 0.05f * size, line, state.minutes,
            text(theme::weightBold, theme::primary, static_cast<int>(size)));
        row(top + inner + 4 + dateHeight / 2, dateHeight, state.date, text(theme::weightText, theme::onSurface, 22));
        row(top + inner + 4 + dateHeight + greetingHeight / 2, greetingHeight, state.greeting,
            text(theme::weightText, theme::onSurfaceVariant, theme::textLg));
    }

    // The pills at the top right: battery, Wi-Fi and the connected Bluetooth device. They are
    // 40 tall and 12 + 22 + 6 + the text + 14 wide.
    {
        struct Chip {
            std::string glyph;
            theme::Color color;
            std::string content;
        };
        std::vector<Chip> chips;
        if (state.hasBattery) {
            // Battery-outline when empty, then battery-10 to battery-90 and the full one.
            const int step = std::clamp(static_cast<int>(std::lround(state.battery / 10.0)), 0, 10);
            const char32_t glyph = state.charging ? 0xF0084
                                   : step == 0    ? 0xF008E
                                                  : 0xF0079 + static_cast<char32_t>(step >= 10 ? 0 : step);
            chips.push_back({utf8(glyph),
                             state.charging ? theme::tnGreen : state.battery <= 15 ? theme::error : theme::onSurface,
                             std::to_string(state.battery) + "%"});
        }
        chips.push_back(state.wifi.empty() ? Chip{utf8(0xF05AA), theme::onSurfaceVariant, "Offline"}
                                           : Chip{utf8(0xF05A9), theme::onSurface, state.wifi});
        if (!state.bluetooth.empty()) chips.push_back({utf8(0xF00AF), theme::primary, state.bluetooth});
        const TextStyle chipText = text(theme::weightText, theme::onSurface, theme::textMd);
        float right = width - margin;
        for (auto it = chips.rbegin(); it != chips.rend(); ++it) {
            const float textWidth = std::min(measure(it->content, chipText), 200.0f);
            const float chipWidth = 12 + 22 + 6 + textWidth + 14;
            const Rect chip{std::round(right - chipWidth), 28.0f + lift, std::round(chipWidth), 40};
            b.shapeOnScreen(chip, 20, faded(theme::surfaceContainerHigh, 0.82f * alpha));
            b.label({chip.x + 12, chip.y, 22, chip.height}, it->glyph, iconSized(it->color, 18), alpha);
            b.label({chip.x + 12 + 22 + 6, chip.y, textWidth + 2, chip.height}, it->content, chipText, alpha, true);
            right = chip.x - 8;
        }
    }

    // The weather at the top left, on the picture itself: a large icon and the temperature, a thin
    // line, then what the sky does and today's high, low and what it feels like.
    if (state.weather.shown) {
        const WeatherView& sky = state.weather;
        const TextStyle big = text(theme::weightBold, theme::onSurface, 30);
        const TextStyle words = text(theme::weightBold, theme::onSurface, theme::textLg);
        const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textMd);
        std::string detail;
        if (!sky.days.empty()) detail = "H " + sky.days.front().high + "  L " + sky.days.front().low;
        detail += (detail.empty() ? "" : "  \u00b7  ") + std::string("feels ") + sky.feelsShort;
        if (!sky.place.empty()) detail += "  \u00b7  " + sky.place;
        const float x = margin, y = 22.0f + lift, h = 64;
        b.label({x, y, 56, h}, sky.glyph, iconSized(theme::primary, 52), alpha);
        const float bigWidth = std::ceil(measure(sky.temperature, big));
        const float tx = x + 56 + 18;
        b.label({tx, y, bigWidth + 4, h}, sky.temperature, big, alpha, true);
        const float lineX = tx + bigWidth + 18;
        b.shapeOnScreen({lineX, y + 14, 1.5f, h - 28}, 0.75f, faded(theme::outlineVariant, alpha));
        const float wx = lineX + 1.5f + 16;
        const float wordsWidth = std::min(320.0f, std::max(measure(sky.words, words), measure(detail, small)) + 4);
        b.label({wx, y + 11, wordsWidth, 22}, sky.words, words, alpha, true);
        b.label({wx, y + 34, wordsWidth, 18}, detail, small, alpha, true);
    }

    // ---- The column of cards ----------------------------------------------------------------
    constexpr float columnWidth = 420, gap = 14;
    constexpr float lyricsArea = 132;  // what the lyrics add under the controls
    const float playerHeight = 196 + (state.lyricsOn ? lyricsArea : 0.0f);
    const float columnX = width - margin - columnWidth;
    const bool wrong = state.status == LockState::Status::Wrong;
    const bool checking = state.status == LockState::Status::Checking;
    const bool hasNote = wrong || checking;

    // How tall the notifications card is: a heading, then up to three rows 18 apart.
    struct Row {
        const LockNote* note;
        float height;
        bool picture;
    };
    std::vector<Row> rows;
    float notesHeight = 146;
    std::size_t hidden = 0;
    {
        float content = 20 + 18 + 72;
        if (!state.notes.empty()) {
            content = 20;
            for (std::size_t i = 0; i < state.notes.size() && rows.size() < 3; ++i) {
                const LockNote& note = state.notes[i];
                const bool picture = note.icon != nullptr;
                const float textHeight = 15 + 1 + 19 + (note.body.empty() ? 0 : 1 + 16);
                rows.push_back({&note, std::max(picture ? 44.0f : 0.0f, textHeight), picture});
                content += 18 + rows.back().height;
            }
            hidden = state.notes.size() - rows.size();
            if (hidden > 0) content += 18 + 16;
        }
        notesHeight = std::min(300.0f, content + 36);
    }
    // The login card: 20 around an avatar block (72, 8, the name 25, and a note of 16 if there
    // is one) and the 52 tall field, 18 apart.
    const float loginHeight = 20 + 72 + 8 + 25 + (hasNote ? 8 + 16 : 0) + 18 + 52 + 20;
    const bool hasPlayer = state.media.available;
    const float total = loginHeight + (hasPlayer ? gap + playerHeight : 0) + gap + notesHeight;
    float next = std::max(88.0f, (height - total) / 2) + lift;

    // Who is logging in, and the password.
    const Rect login{std::round(columnX + state.shake), std::round(next), columnWidth, loginHeight};
    b.shapeOnScreen(login, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.88f * alpha));
    b.scene.pills.push_back(login);
    avatar(b, login.x + columnWidth / 2, login.y + 20 + 36, state.user, alpha);
    const float nameTop = login.y + 20 + 72 + 8;
    b.label({login.x + 20, nameTop, columnWidth - 40, 25}, state.user, text(theme::weightBold, theme::onSurface, 20),
            alpha);
    if (hasNote)
        b.label({login.x + 20, nameTop + 25 + 8, columnWidth - 40, 16}, checking ? "Checking…" : "Wrong password",
                text(theme::weightText, wrong ? theme::error : theme::onSurfaceVariant, theme::textMd), alpha);

    const Rect field{login.x + 20, login.y + loginHeight - 20 - 52, columnWidth - 40, 52};
    b.shapeOnScreen(field, 26, faded(wrong ? theme::error : theme::primary, alpha));  // the 2 px border
    b.shapeOnScreen({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 24,
                    faded(theme::surfaceContainerHighest, alpha));
    b.label({field.x + 8, field.y, 36, field.height}, glyphLock, iconSized(theme::onSurfaceVariant, 18), alpha);
    constexpr float textLeft = 8 + 36 + 2;  // the text starts after the lock icon
    if (state.typed == 0) {
        b.shapeOnScreen({field.x + textLeft, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
        b.label({field.x + textLeft, field.y, field.width - textLeft - 56, field.height}, "Password",
                text(theme::weightText, theme::onSurfaceVariant, 18), alpha, true);
    } else {
        // One dot per character, 13 across and 15 apart as the bullet is in bar-new; a long
        // password shows the first ones.
        const int shown = std::min(state.typed, 12);
        for (int i = 0; i < shown; ++i)
            b.shapeOnScreen({field.x + textLeft + 1 + static_cast<float>(i) * 15, field.y + (field.height - 13) / 2, 13, 13},
                            6.5f, faded(theme::onSurface, alpha));
    }
    const Rect submit{field.x + field.width - 6 - 40, field.y + 6, 40, 40};
    const Control submitControl{ControlKind::LockSubmit};
    b.buttonOnScreen(submitControl, submit, b.pressedRadius(submitControl, 20, theme::shapeSm),
                     faded(theme::primary, alpha), theme::onPrimary);
    b.label(submit, utf8(0xF0054), iconSized(theme::onPrimary, 20), alpha);
    if (state.capsLock)
        b.label({submit.x - 64, field.y, 60, field.height}, "CAPS", text(theme::weightBold, theme::tertiary, theme::textSm),
                alpha);
    next = login.y + loginHeight + gap;

    // What is playing: the cover blurred behind, the controls and a wavy progress line.
    if (hasPlayer) {
        const MediaState& now = state.media;
        const Rect card{std::round(columnX), std::round(next), columnWidth, playerHeight};
        const theme::Color accent = state.tint ? state.tint->accent : theme::primary;
        const theme::Color onAccent = state.tint ? state.tint->base : theme::onPrimary;
        const theme::Color shade = state.tint ? state.tint->base : theme::surfaceContainerHigh;
        b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.88f * alpha));
        // Pictures come after a layer's shapes, so the blurred cover has a layer of its own and
        // what lies over it another.
        b.layer = &b.scene.status;
        if (state.blurred) b.layer->pictures.push_back({card, theme::shapeXl, state.blurred, alpha, true});
        b.layer = &b.scene.deviceList;
        b.shapeOnScreen(card, theme::shapeXl, faded(shade, (state.blurred ? 0.64f : 0.0f) * alpha));

        const Rect cover{card.x + 20, card.y + 20, 104, 104};
        if (now.art) {
            b.layer->pictures.push_back({cover, theme::shapeLg, now.art, alpha});
        } else {
            b.shapeOnScreen(cover, theme::shapeLg, faded(theme::primaryContainer, alpha));
            b.label(cover, theme::glyphMusic, iconSized(theme::onPrimaryContainer, 40), alpha);
        }
        const float textX = card.x + 138;
        const float textWidth = card.width - 138 - 20;
        b.label({textX, card.y + 22, textWidth, 25}, now.title.empty() ? "Nothing playing" : now.title,
                text(theme::weightBold, theme::onSurface, 20), alpha, true);
        b.label({textX, card.y + 22 + 25 + 3, textWidth, 16}, now.artist, text(theme::weightText, accent, theme::textMd),
                alpha, true);

        // Previous, play or pause and next, 4 apart, in the row at the cover's foot.
        const float rowY = card.y + 20 + 104 - 42 + 21;
        const auto transport = [&](ControlKind kind, float left, float size, bool enabled, theme::Color fill,
                                   theme::Color ink, const std::string& glyph, int glyphSize, float radius) {
            const Rect rect{left, rowY - size / 2, size, size};
            const Control control{kind};
            if (enabled) {
                b.buttonOnScreen(control, rect, b.pressedRadius(control, radius, theme::shapeSm), faded(fill, alpha), ink);
                b.label(rect, glyph, iconSized(ink, glyphSize), alpha);
            } else {
                b.label(rect, glyph, iconSized(ink, glyphSize), alpha * 0.38f);
            }
        };
        const theme::Color none{0, 0, 0, 0};
        transport(ControlKind::Previous, textX, 38, now.canPrevious, none, theme::onSurface, theme::glyphPrev, 18, 19);
        transport(ControlKind::Play, textX + 38 + 4, 42, now.canToggle, accent, onAccent,
                  now.playing ? theme::glyphPause : theme::glyphPlay, 20, lerp(14.0f, 21.0f, clamp01(ui.playing())));
        transport(ControlKind::Next, textX + 38 + 4 + 42 + 4, 38, now.canNext, none, theme::onSurface, theme::glyphNext, 18,
                  19);

        // The progress: the part played waves while the music plays, the rest is a plain line.
        const float lineX = card.x + 20, lineWidth = columnWidth - 40, lineY = card.y + 140 + 10;
        const bool known = now.length > 0;
        const float fraction = known ? static_cast<float>(std::clamp(now.position / now.length, 0.0, 1.0)) : 0.0f;
        constexpr float thickness = 4, edge = thickness / 2, wavelength = 22;
        const float tip = std::clamp(lineWidth * fraction, edge, lineWidth - edge);
        const float amplitude = 3.0f * clamp01(ui.playing());
        b.shapeOnScreen({lineX + tip - edge, lineY - edge, lineWidth - tip + edge, thickness}, edge,
                        faded(theme::outlineVariant, alpha));
        // The ends are round, so the line runs between the centres of its end caps.
        b.waves().push_back({lineX + edge, lineY, tip - edge, amplitude, wavelength,
                             state.phase * 2.12f + lineX / wavelength * 6.2831853f, thickness,
                             faded(accent, alpha)});
        const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
        const float timesY = card.y + 162 + 7.5f;
        const std::string played = duration(now.position), whole = known ? duration(now.length) : "--:--";
        b.label({lineX, timesY - 8, 80, 16}, played, small, alpha, true);
        const float wholeWidth = measure(whole, small);
        b.label({lineX + lineWidth - wholeWidth - 1, timesY - 8, wholeWidth + 2, 16}, whole, small, alpha, true);
        if (state.lyricsOn && state.lyricRows && state.lyricRows->size() == state.lyrics.lines->text.size()) {
            // The sung line sits a little above the middle of the area; the others fade away
            // with their distance, and the ones at the edges fade out instead of being cut.
            const LyricLines& lines = *state.lyrics.lines;
            const auto count = static_cast<int>(lines.text.size());
            constexpr float smallRow = 19, bigRow = 30, pad = 10;
            constexpr float romanSmallRow = 18, romanBigRow = 20;
            const Rect area{card.x + 20, card.y + 196 - 6, lockLyricWidth, lyricsArea - 20};
            const bool synced = lines.synced;
            const float position = synced ? ui.lyricPosition() : 0.0f;
            std::vector<float> top(static_cast<std::size_t>(count) + 1, 0.0f), tall(static_cast<std::size_t>(count));
            for (int i = 0; i < count; ++i) {
                const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
                const float small = static_cast<float>(rows.small) * smallRow + romanRoom(rows.romanSmall, romanSmallRow) + pad;
                const float big = static_cast<float>(rows.large) * bigRow + romanRoom(rows.romanLarge, romanBigRow) + pad;
                const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
                tall[static_cast<std::size_t>(i)] = small + near * (big - small);
                top[static_cast<std::size_t>(i) + 1] = top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)];
            }
            const float at = std::clamp(position, 0.0f, static_cast<float>(count - 1));
            const int first = static_cast<int>(std::floor(at));
            const int second = std::min(first + 1, count - 1);
            const float mix = at - static_cast<float>(first);
            const auto middle = [&](int i) {
                return top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)] / 2;
            };
            const float furthest = std::max(0.0f, top[static_cast<std::size_t>(count)] - area.height);
            const auto start = [&](int i) { return std::min(middle(i) - area.height * 0.4f, top[static_cast<std::size_t>(i)]); };
            const float offset = synced ? std::clamp(lerp(start(first), start(second), mix), 0.0f, furthest)
                                        : 0.0f;
            const int nearest = synced ? static_cast<int>(std::lround(position)) : -1;
            for (int i = 0; i < count; ++i) {
                const float y = area.y + top[static_cast<std::size_t>(i)] - offset;
                const float height = tall[static_cast<std::size_t>(i)];
                if (y + height < area.y - 6 || y > area.y + area.height + 6) continue;
                const bool big = i == nearest;
                const float centre = y + height / 2;
                float base = 0.8f;
                if (synced) {
                    const float distance = static_cast<float>(std::abs(i - nearest));
                    base = big ? 1.0f : std::max(0.15f, 0.45f - 0.15f * (distance - 1));
                }
                const float edge = clamp01((centre - area.y) / 30) * clamp01((area.y + area.height - centre) / 30);
                const float lineAlpha = alpha * base * edge;
                if (lineAlpha <= 0.01f) continue;
                const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
                TextStyle style = lockLyricStyle(big);
                style.maxLines = std::max(1, big ? rows.large : rows.small);
            // Its share of the height, as that glides between the two sizes.
            const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
            const float romanTall = lerp(romanRoom(rows.romanSmall, romanSmallRow),
                                         romanRoom(rows.romanLarge, romanBigRow), near);
            if (romanTall > 0) {
                TextStyle under = lyricRomanStyle(big);
                under.maxLines = big ? rows.romanLarge : rows.romanSmall;
                if (big && i == state.lyrics.index && state.lyrics.current.wordLit) {
                    under.litBytes = state.lyrics.current.romanLitBytes;
                    under.litColor = accent;
                }
                b.label({area.x, y + height - pad / 2 - romanTall + romanGap, area.width, romanTall - romanGap}, lines.roman[static_cast<std::size_t>(i)], under, lineAlpha, true);
            }
                std::string content = lines.text[static_cast<std::size_t>(i)];
                if (big) {
                    style.color = state.lyrics.current.wordLit ? theme::onSurfaceVariant : accent;
                    if (i == state.lyrics.index && state.lyrics.current.wordLit &&
                        state.lyrics.current.text == content) {
                        style.litBytes = state.lyrics.current.litBytes;
                        style.litColor = accent;
                    }
                }
                b.label({area.x, y + pad / 2, area.width, height - pad - romanTall}, std::move(content), style, lineAlpha, true);
            }
        }
        b.layer = nullptr;
        next = card.y + playerHeight + gap;
    }

    // The notifications that came while locked.
    {
        const Rect card{std::round(columnX), std::round(next), columnWidth, notesHeight};
        b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.88f * alpha));
        b.scene.pills.push_back(card);
        b.label({card.x + 20, card.y + 18, columnWidth - 40, 20},
                state.notes.empty() ? std::string("Notifications")
                                    : "Notifications  ·  " + std::to_string(state.notes.size()),
                text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);
        float y = card.y + 18 + 20 + 18;
        if (state.notes.empty()) {
            b.label({card.x, y + 25 - 16, card.width, 32}, utf8(0xF009A), iconSized(theme::primary, 28), alpha);
            b.label({card.x, y + 55 - 8, card.width, 16}, "You are all caught up",
                    text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha);
        }
        const float contentWidth = columnWidth - 40;
        for (const Row& row : rows) {
            const LockNote& note = *row.note;
            if (row.picture) {
                const Rect icon{card.x + 20, y, 44, 44};
                b.scene.pictures.push_back({icon, theme::shapeMd, note.icon, alpha});
            }
            const float textX = card.x + 20 + (row.picture ? 44 + 12 : 0);
            const float textWidth = contentWidth - (row.picture ? 44 + 12 : 0);
            const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
            const float ageWidth = measure(note.ago, small);
            b.label({textX, y, textWidth - ageWidth - 6, 15}, note.app, small, alpha, true);
            b.label({textX + textWidth - ageWidth - 1, y, ageWidth + 2, 15}, note.ago, small, alpha, true);
            b.label({textX, y + 16, textWidth, 19}, note.summary, text(theme::weightBold, theme::onSurface, 15), alpha, true);
            if (!note.body.empty())
                b.label({textX, y + 16 + 19 + 1, textWidth, 16}, note.body,
                        text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);
            y += row.height + 18;
        }
        if (hidden > 0)
            b.label({card.x + 20, y, contentWidth, 16}, "+" + std::to_string(hidden) + " more",
                    text(theme::weightText, theme::primary, theme::textMd), alpha, true);
    }

    // The session buttons, bottom left. The first click on one arms it: it widens into
    // "Log out?" and the next click does it.
    {
        struct Button {
            const char* id;
            char32_t glyph;
            const char* label;
        };
        const Button list[] = {{"logout", 0xF0343, "Log out?"}, {"reboot", 0xF0709, "Restart?"},
                               {"poweroff", 0xF0425, "Power off?"}};
        const TextStyle confirm = text(theme::weightBold, theme::onErrorContainer, theme::textLg);
        std::array<float, 3> widths{};
        float row = 0;
        for (int i = 0; i < 3; ++i) {
            const float armed = std::clamp(state.armed[static_cast<std::size_t>(i)], 0.0f, 1.2f);
            widths[static_cast<std::size_t>(i)] = 52 + armed * (8 + measure(list[i].label, confirm) + 16);
            row += widths[static_cast<std::size_t>(i)] + (i < 2 ? 8 : 0);
        }
        const Rect bar{margin, height - 40 - 68 + lift, row + 16, 68};
        b.shapeOnScreen(bar, 34, faded(theme::surfaceContainerHigh, 0.82f * alpha));
        b.scene.pills.push_back(bar);
        float x = bar.x + 8;
        for (int i = 0; i < 3; ++i) {
            const float armed = clamp01(state.armed[static_cast<std::size_t>(i)]);
            const Rect rect{x, bar.y + 8, widths[static_cast<std::size_t>(i)], 52};
            const Control control{ControlKind::PowerAction, list[i].id};
            const theme::Color fill = theme::mix(theme::surfaceContainerHighest, theme::errorContainer, armed);
            const theme::Color ink = theme::mix(theme::onSurface, theme::onErrorContainer, armed);
            b.buttonOnScreen(control, rect, b.pressedRadius(control, lerp(26.0f, 20.0f, armed), theme::shapeMd),
                             faded(fill, alpha), ink);
            b.label({rect.x, rect.y, 52, 52}, utf8(list[i].glyph), iconSized(ink, 22), alpha);
            if (armed > 0.05f)
                b.label({rect.x + 52 + 2, rect.y, rect.width - 52 - 2, 52}, list[i].label, confirm, alpha * armed, true);
            x += rect.width + 8;
        }
    }
    return std::move(b.scene);
}

theme::Color calendarColour(int source) {
    switch (source % 7) {
        case 0: return theme::primary;
        case 1: return theme::tnOrange;
        case 2: return theme::tnGreen;
        case 3: return theme::secondary;
        case 4: return theme::tnYellow;
        case 5: return theme::tertiary;
        default: return theme::tnRed;
    }
}

TextStyle windowTitleStyle() { return text(theme::weightText, theme::onSurface); }

Control Scene::controlAt(float x, float y) const {
    for (const HitArea& hit : std::views::reverse(hits)) {
        const Rect& r = hit.rect;
        if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) return hit.control;
    }
    return {};
}

std::optional<Rect> Scene::areaOf(const Control& control) const {
    for (const HitArea& hit : hits) {
        if (hit.control == control) return hit.rect;
    }
    return std::nullopt;
}

std::optional<AudioTarget> audioTarget(const Control& control) {
    switch (control.kind) {
        case ControlKind::Volume: return AudioTarget{AudioTarget::Kind::Output};
        case ControlKind::Level:
        case ControlKind::Mute:
        case ControlKind::LevelArea:
        case ControlKind::DeviceMenu: break;
        default: return std::nullopt;
    }
    if (control.id == "out") return AudioTarget{AudioTarget::Kind::Output};
    if (control.id == "in") return AudioTarget{AudioTarget::Kind::Input};
    std::uint32_t index = 0;
    const char* const end = control.id.data() + control.id.size();
    const auto [stopped, error] = std::from_chars(control.id.data(), end, index);
    if (error != std::errc{} || stopped != end) return std::nullopt;
    return AudioTarget{AudioTarget::Kind::App, index};
}

std::size_t trayMenuDepth(const TrayMenu* menu, const std::vector<int>& path) {
    return menu ? follow(*menu, path).second : 0;
}

float trayMenuHeight(const TrayMenu* menu, const std::vector<int>& path) {
    const float rows = menu ? rowsHeight(follow(*menu, path).first->children) : 0.0f;
    // A line of text stands in for a menu with nothing in it.
    return menuHeader + (rows > 0 ? std::min(rows, menuListMax) : menuRow);
}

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

// ---- The password prompt -------------------------------------------------------------------

TextStyle privacyStyle() { return text(theme::weightText, theme::onTertiaryContainer); }

TextStyle promptMessageStyle() {
    TextStyle style = text(theme::weightText, theme::onSurface, 14);
    style.maxLines = 5;
    style.centred = true;
    return style;
}

TextStyle promptCommandStyle() {
    TextStyle style = text(400, theme::onSurfaceVariant, theme::textSm);
    style.family = "monospace";
    style.maxLines = 3;
    return style;
}

Scene layoutPrompt(float width, float height, const PromptState& state, const Interaction& ui) {
    BarState dummy;
    Builder b{dummy, ui, height, {}};
    Scene& scene = b.scene;
    const float alpha = clamp01(state.present);
    b.shapeOnScreen({0, 0, width, height}, 0.0f, faded({0, 0, 0, 1}, 0.55f * alpha));

    const float messageHeight = 20.0f * static_cast<float>(std::clamp(state.messageLines, 1, 5));
    const float commandHeight =
        state.command.empty() ? 0 : 12 + 18.0f * static_cast<float>(std::clamp(state.commandLines, 1, 3)) + 12;
    const std::string note = state.checking ? "Checking\u2026" : !state.error.empty() ? state.error : state.info;
    const float cardHeight = 24 + 56 + 14 + 26 + 8 + messageHeight + (commandHeight > 0 ? 14 + commandHeight : 0) + 16 +
                             40 + 10 + 52 + 8 + 18 + 12 + 44 + 24;
    // It grows a little into place.
    const float lift = (1 - state.present) * 24;
    const Rect card{std::round((width - promptWidth) / 2 + state.shake), std::round((height - cardHeight) / 2 + lift),
                    promptWidth, cardHeight};
    b.shapeOnScreen({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeXl + 1,
                    faded(theme::outlineVariant, alpha));
    b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, alpha));
    scene.popupPanels.push_back(card);
    scene.hits.push_back({card, {ControlKind::Panel}});
    const float left = card.x + 24;
    float y = card.y + 24;

    const Rect badge{card.x + (promptWidth - 56) / 2, y, 56, 56};
    b.shapeOnScreen(badge, 20, faded(theme::primaryContainer, alpha));
    if (state.icon) {
        scene.pictures.push_back({{badge.x + 10, badge.y + 10, 36, 36}, 6, state.icon, alpha});
    } else {
        b.label(badge, "\U000F099D", iconSized(theme::onPrimaryContainer, 28), alpha);
    }
    y += 56 + 14;
    b.label({left, y, promptTextWidth, 26}, "Password needed", text(theme::weightBold, theme::onSurface, 20), alpha);
    y += 26 + 8;
    b.label({left, y, promptTextWidth, messageHeight}, state.message, promptMessageStyle(), alpha);
    y += messageHeight;
    if (commandHeight > 0) {
        y += 14;
        b.shapeOnScreen({left, y, promptTextWidth, commandHeight}, theme::shapeMd, faded(theme::surfaceContainerLow, alpha));
        b.label({left + 12, y, promptTextWidth - 24, commandHeight}, state.command, promptCommandStyle(), alpha, true);
        y += commandHeight;
    }
    y += 16;

    // Who answers. With several to choose from it is a button.
    {
        const Control control{ControlKind::PromptUser};
        const Rect row{left, y, promptTextWidth, 40};
        if (state.canSwitch) {
            b.buttonOnScreen(control, row, b.pressedRadius(control, 20, theme::shapeSm),
                             faded(theme::surfaceContainerHighest, alpha), theme::onSurface);
        } else {
            b.shapeOnScreen(row, 20, faded(theme::surfaceContainer, alpha));
        }
        b.label({row.x + 8, row.y, 32, 40}, glyphAccount, iconSized(theme::primary, 20), alpha);
        b.label({row.x + 44, row.y, row.width - 130, 40}, state.user, text(theme::weightBold, theme::onSurface), alpha, true);
        if (state.canSwitch)
            b.label({row.x + row.width - 80, row.y, 68, 40}, "Change", text(theme::weightText, theme::primary, theme::textSm), alpha);
        y += 40 + 10;
    }

    const bool wrong = !state.error.empty() && !state.checking;
    const Rect field{left, y, promptTextWidth, 52};
    b.shapeOnScreen(field, 26, faded(wrong ? theme::error : theme::primary, alpha));
    b.shapeOnScreen({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 24, faded(theme::surfaceContainerHighest, alpha));
    b.label({field.x + 8, field.y, 36, field.height}, glyphLock, iconSized(theme::onSurfaceVariant, 18), alpha);
    const float textX = field.x + 46;
    const float right = state.canReveal ? 52.0f : 18.0f;
    if (state.typed == 0) {
        if (!state.checking && !state.stopped)
            b.shapeOnScreen({textX, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
        b.label({textX + 6, field.y, field.width - 46 - right - 6, field.height}, state.prompt,
                text(theme::weightText, theme::onSurfaceVariant, theme::textLg), alpha, true);
    } else if (!state.text.empty()) {
        b.label({textX, field.y, field.width - 46 - right, field.height}, state.text,
                text(theme::weightText, theme::onSurface, theme::textLg), alpha, true);
    } else {
        const int most = static_cast<int>((field.width - 46 - right - (state.capsLock ? 44 : 0)) / 15);
        for (int i = 0; i < std::min(state.typed, most); ++i)
            b.shapeOnScreen({textX + 1 + static_cast<float>(i) * 15, field.y + 20.5f, 11, 11}, 5.5f, faded(theme::onSurface, alpha));
    }
    if (state.capsLock)
        b.label({field.x + field.width - right - 44, field.y, 40, field.height}, "CAPS",
                text(theme::weightBold, theme::tertiary, theme::textSm), alpha);
    if (state.canReveal) {
        const Control reveal{ControlKind::PromptReveal};
        const Rect eye{field.x + field.width - 46, field.y + 6, 40, 40};
        b.buttonOnScreen(reveal, eye, b.pressedRadius(reveal, 20, theme::shapeSm), {0, 0, 0, 0}, theme::onSurface);
        b.label(eye, state.revealed ? "\U000F0209" : "\U000F0208", iconSized(theme::onSurfaceVariant, 20), alpha);
    }
    y += 52 + 8;
    if (!note.empty())
        b.label({left + 8, y, promptTextWidth - 16, 18}, note,
                text(theme::weightText, wrong ? theme::error : theme::onSurfaceVariant, theme::textMd), alpha);
    else
        b.label({left + 8, y, promptTextWidth - 16, 18}, state.action, text(theme::weightText, theme::outline, theme::textSm), alpha);
    y += 18 + 12;

    const float half = (promptTextWidth - 10) / 2;
    const Control no{ControlKind::PromptCancel}, yes{ControlKind::PromptAccept};
    const Rect noRect{left, y, half, 44}, yesRect{left + half + 10, y, half, 44};
    b.buttonOnScreen(no, noRect, b.pressedRadius(no, 22, theme::shapeSm), faded(theme::surfaceContainerHighest, alpha), theme::onSurface);
    b.label(noRect, "Cancel", text(theme::weightBold, theme::onSurface, 14), alpha);
    const bool ready = state.stopped || (state.typed > 0 && !state.checking);
    b.buttonOnScreen(yes, yesRect, b.pressedRadius(yes, 22, theme::shapeSm),
                     faded(ready ? theme::primary : theme::surfaceContainerHighest, alpha), ready ? theme::onPrimary : theme::outline);
    b.label(yesRect, state.stopped ? "Try again" : "Continue",
            text(theme::weightBold, ready ? theme::onPrimary : theme::outline, 14), alpha);
    return std::move(b.scene);
}

// ---- The colour picker -----------------------------------------------------------------------

Scene layoutPicker(float width, float height, const PickerState& state, const Interaction& ui) {
    BarState dummy;
    Builder b{dummy, ui, height, {}};
    if (!state.shown || state.pixels.empty()) return std::move(b.scene);
    constexpr float lens = 168, pad = 8, foot = 40, away = 22;
    const float cardWidth = lens + 2 * pad, cardHeight = lens + pad + foot;
    // Beside the pointer, on whichever side there is room.
    float x = state.x + away, y = state.y + away;
    if (x + cardWidth > width - 4) x = state.x - away - cardWidth;
    if (y + cardHeight > height - 4) y = state.y - away - cardHeight;
    x = std::round(std::clamp(x, 4.0f, std::max(4.0f, width - cardWidth - 4)));
    y = std::round(std::clamp(y, 4.0f, std::max(4.0f, height - cardHeight - 4)));
    b.shapeOnScreen({x - 1, y - 1, cardWidth + 2, cardHeight + 2}, theme::shapeLg + 1, theme::outlineVariant);
    b.shapeOnScreen({x, y, cardWidth, cardHeight}, theme::shapeLg, theme::surface);
    const float left = x + pad, top = y + pad;
    const auto edge = [&](int i) { return std::round(lens * static_cast<float>(i) / static_cast<float>(state.across)); };
    for (int row = 0; row < state.across; ++row)
        for (int column = 0; column < state.across; ++column) {
            const auto i = static_cast<std::size_t>(row * state.across + column);
            b.shapeOnScreen({left + edge(column), top + edge(row), edge(column + 1) - edge(column), edge(row + 1) - edge(row)}, 0.0f,
                            state.pixels[i]);
        }
    // A dark and a light frame around the middle one: one of them shows on any colour.
    const int half = state.across / 2;
    const Rect middle{left + edge(half), top + edge(half), edge(half + 1) - edge(half), edge(half + 1) - edge(half)};
    const auto frame = [&](float out, theme::Color color) {
        const Rect r{middle.x - out, middle.y - out, middle.width + 2 * out, middle.height + 2 * out};
        b.shapeOnScreen({r.x, r.y, r.width, 1}, 0.0f, color);
        b.shapeOnScreen({r.x, r.y + r.height - 1, r.width, 1}, 0.0f, color);
        b.shapeOnScreen({r.x, r.y, 1, r.height}, 0.0f, color);
        b.shapeOnScreen({r.x + r.width - 1, r.y, 1, r.height}, 0.0f, color);
    };
    frame(1, {1, 1, 1, 1});
    frame(2, {0, 0, 0, 1});
    const float line = top + lens;
    b.shapeOnScreen({left + 2, line + 10, 20, 20}, 6, theme::outline);
    b.shapeOnScreen({left + 3, line + 11, 18, 18}, 5, state.pixels[state.pixels.size() / 2]);
    b.label({left + 30, line, lens - 30, foot}, state.code, text(theme::weightBold, theme::onSurface), 1.0f, true);
    return std::move(b.scene);
}
