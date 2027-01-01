#pragma once

// What the files in this folder share: sizes, text styles and small helpers, and the Builder that collects a frame.
// The rest of the shell includes only scene.hpp.

#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <format>
#include <memory>
#include <optional>
#include <ranges>
#include <string>
#include <utility>
#include <vector>

#include "../config.hpp"
#include "../renderer.hpp"
#include "../scene.hpp"

namespace drawing {

inline constexpr float barHeight = theme::barHeight;
inline constexpr float padding = theme::pillPadding;
inline constexpr float item = barHeight - 2 * padding;  // size of a round item in a pill
inline constexpr float full = item / 2;  // radius of a fully round item
inline constexpr float spacing = 4;
inline constexpr float switcherTop = 116;  // the player switcher, below the panel's top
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

inline constexpr float rowBottom = 12;      // under the open popups' bottom row
inline constexpr float calendarWidth = 256;

inline constexpr float largeTop = 70;  // below the panel's top
inline constexpr float largeHeight = 40;

// The tray menu popup.
inline constexpr float menuWidth = theme::trayMenuWidth;
inline constexpr float menuRow = theme::trayRow;
inline constexpr float menuSeparator = theme::traySeparator;

// The audio popup.
inline constexpr float audioWidth = theme::audioPopupWidth;
inline constexpr float cardInset = 8;  // card to panel edge
inline constexpr float cardRadius = theme::shapeXl - cardInset;  // its corners follow the panel's
inline constexpr float cardHeight = theme::audioCardHeight;

inline constexpr float cardWidth = audioWidth - 2 * cardInset;  // once the popup is open

inline float lerp(float from, float to, float t) { return from + (to - from) * t; }
inline float clamp01(float t) { return std::clamp(t, 0.0f, 1.0f); }

TextStyle text(int weight, theme::Color color, float size = theme::textMd);
TextStyle icon(theme::Color color);
TextStyle iconSized(theme::Color color, float size);

// The colour at a share of its opacity.
theme::Color faded(theme::Color color, float opacity);

// The audio popup's app card with room for a number of rows, which need not be
// whole while it grows. An empty list is a line of text.
float appsHeight(float rows);

// Its three cards, top to bottom.
float cardStack(float rows);

// A glyph for what BlueZ says a device is.
const char* bluetoothGlyph(const std::string& kind);

const char* volumeGlyph(float level, bool muted);

// The battery glyphs of the Material Design icons: outline when empty, then 10 to 90 and full.
std::string batteryGlyph(int percent, bool charging);

inline constexpr float powerCard = 118;
inline constexpr float deviceRow = 30;
inline constexpr std::size_t deviceRowsMax = 6;
float devicesHeight(const PowerState& p);

inline constexpr float powerProfiles = 92;
float powerBodyHeight(const PowerState& p);

// The first bytes that make up one character.
std::string initial(const std::string& text);

float rowHeight(const TrayEntry& entry);

std::string percentage(float level);

// Seconds as 1:05 or 1:02:03.
std::string duration(double seconds);

// How visible each part of the player popup is.
struct Fades {
    float heading;   // title and artist
    float progress;  // progress bar and times
    float players;   // player switcher
    float meter;     // visualizer
};

// The height of a romanized line under a lyric line: its rows and a little space above them.
inline constexpr float romanGap = 5;
constexpr float romanRoom(int rows, float row) { return rows > 0 ? static_cast<float>(rows) * row + romanGap : 0.0f; }
// How much of a lyric shows at its height in the list: `above` and `below` are what the list hides at its ends, `sung`
// (0 to 1) is how much the line is the one being sung.
float lyricEdge(float centre, const Rect& area, float above, float below, float depth, float sung);

inline constexpr const char* glyphAccount = "\U000F0009";
inline constexpr const char* glyphLock = "\U000F033E";
inline constexpr const char* glyphScan = "\U000F0349";

// How many characters a title has, wide ones counting double: for a pill that fits its text.
float titleWidthGuess(const std::string& title, float perLetter);

// Collects one frame. Layout is written for a bar at the top of the screen;
// for a bottom bar every rectangle is mirrored, so popups grow upwards.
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

}  // namespace drawing
