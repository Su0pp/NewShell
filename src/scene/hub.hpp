#pragma once

// The control centre: sizes, icons, and the HubBuilder that lays out its panel and the notifications' cards.

#include "builder.hpp"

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
    void banner(float y, float alpha, float dx);
    float levels(float y, float alpha, float dx);
    void levelRow(float y, bool volume, float alpha, float dx);
    void tile(const Rect& r, const char* id, const char* glyph, const std::string& title,
              const std::string& status, float on, bool enabled, float alpha);
    // What the main page leaves out on a screen that is too low for all of it.
    struct Cut {
        bool system = false, players = false, phone = false;
        std::size_t drives = 4;  // rows at most
    };
    Cut cut;
    void makeRoom(float y);
    float playerHeight() const;
    float drivesHeight() const;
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

}  // namespace drawing
