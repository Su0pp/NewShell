#pragma once

// The control centre: sizes, icons, and the HubBuilder that lays out its panel and the notifications' cards.

#include "builder.hpp"
#include "layout.hpp"

namespace drawing {

// The same as in the bar's popups: cards near the panel's edge, and near each other.
inline constexpr float hubMargin = cardInset;
inline constexpr float hubGap = theme::audioGap;
inline constexpr float hubInner = hubPanelWidth - 2 * hubMargin;

inline constexpr const char* glyphCable = "\U000F0200";
inline constexpr const char* glyphOpenFolder = "\U000F0770";
inline constexpr const char* glyphWifi = "\U000F05A9";
inline constexpr const char* glyphBell = "\U000F009A";
inline constexpr const char* glyphBellOff = "\U000F009B";
inline constexpr const char* glyphWifiOff = "\U000F05AA";

// The signal strength as an icon; a lock marks a network that wants a password.
const char* wifiGlyph(int strength, bool locked);

const char* phoneGlyph(const std::string& kind);

std::string phoneStatus(const PhoneDevice& device);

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

    // ---- The page that is being drawn ----
    // While the panel changes page there are two, each faded and shifted by its own amount.
    float alpha = 1, shift = 0;
    void page(Box content, float shown, float dx);

    // ---- What the pages are made of ----
    // A line of text, and an icon in the middle of its place. `strength` is out of the page's.
    Box words(std::string content, const TextStyle& style, float strength = 1, bool left = true);
    Box glyph(const char* icon, float size, theme::Color color, float strength = 1);
    // A shape under what is in the box.
    Box filled(Box box, float radius, theme::Color color);
    // The same, as something to click. `resting` is its radius while it is not pressed.
    Box pressed(Box box, const Control& control, float resting, theme::Color color, theme::Color ink, bool enabled = true);
    // A round button with an icon, and one with words.
    Box roundButton(const Control& control, float size, const char* icon, float iconSize, theme::Color color, theme::Color ink, bool enabled = true,
                    std::optional<float> resting = {});
    Box chip(const Control& control, const std::string& content, float width, float height, theme::Color color, theme::Color ink, int weight);
    // An icon, a name over a line of detail, and what stands at the right.
    Box entry(Box icon, float iconGap, Box name, Box detail, float top, float between, std::optional<Box> right, float rightGap);
    // The head of every page but the main one: the way back, what the page is, and its buttons.
    Box pageHead(const std::string& title, const std::string& subtitle, std::vector<Box> buttons);
    // What a page shows when it has nothing to list.
    Box nothing(const char* icon, const std::string& line, const std::string& detail = "");

    // ---- The main page ----
    Box mainPage();
    Box banner();
    Box levels();
    Box levelRow(bool volume);
    Box tiles();
    Box tile(const char* id, const char* icon, const std::string& title, const std::string& status, float on, bool enabled);
    Box phoneCard();
    Box systemCard();
    Box drivesCard();
    Box playerCard();

    // ---- The others ----
    Box bluetoothPage();
    Box bluetoothQuestion();
    Box bluetoothRow(const BluetoothState::Device& device);
    Box wifiPage();
    Box wifiRow(const WifiState::Network& network);
    Box wifiField();
    Box linkRow(const LinksState::Link& link);
    Box phonePage();
    Box phoneRow(const PhoneDevice& device);
    void powerMenu();

    // ---- Notifications, which the toasts share (notes.cpp) ----
    void notifications(float y, float alpha, float dx);
    void silencedList(float top, float alpha, float dx);
    float noteCard(float y, const NotificationView& note, bool toast, bool interactive,
                   bool muted, float alpha, float dx);
    void toastStack(const ToastState& toasts);
};

}  // namespace drawing
