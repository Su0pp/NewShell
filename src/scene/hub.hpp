#pragma once

// The control centre: sizes, icons, and the HubBuilder that lays out its panel and the notifications' cards.

#include "widgets.hpp"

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

struct HubBuilder : Widgets {
    const HubState& hub;
    BarState dummy;
    Builder own;
    float originX;
    float originY = 8;
    float height;  // of the panel itself

    HubBuilder(const HubState& state, const Interaction& ui, float surfaceHeight)
        : Widgets(own),
          hub(state),
          dummy(makeDummy(state)),
          own{dummy, ui, surfaceHeight, {}},
          originX(own.whole(lerp(hubSurfaceWidth, 12, state.slide))),
          height(surfaceHeight - 16) {}

    static BarState makeDummy(const HubState& state) {
        BarState bar;
        // The panel runs the height of the screen, so it is never mirrored; only
        // the surface's margins follow the bar's edge.
        bar.atBottom = false;
        bar.scale = state.scale;
        bar.audio = state.audio;
        return bar;
    }

    // A rectangle given in the panel's coordinates, as it lies on the surface.
    Rect at(float x, float y, float w, float h, float dx = 0) const {
        return b.place({originX + x + dx, originY + y, w, h});
    }

    void layerTo(Layer* layer) { b.layer = layer; }

    void build();

    // ---- The page that is being drawn ----
    // While the panel changes page there are two, each faded and shifted by its own amount.
    float shift = 0;
    void page(Box content, float shown, float dx);

    // ---- What the pages are made of ----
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
    Box notifications();
    Box noteHeading(const std::string& app, std::size_t count);
    Box noteCard(const NotificationView& note, bool toast, bool interactive, bool muted);
    Box silencedRow(const std::string& app);
    void toastStack(const ToastState& toasts);
};

}  // namespace drawing
