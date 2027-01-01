#pragma once

#include <chrono>
#include <cstdint>
#include <vector>

#include "window.hpp"

// A window that lies on a monitor, beside or over the programs' own: the bar, the dock, the launcher, every popup.
class LayerWindow : public Window {
public:
    ~LayerWindow() override;

    // The compositor took the surface away (its monitor is gone).
    bool gone() const { return gone_; }

protected:
    static constexpr std::uint32_t edgeTop = ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP, edgeBottom = ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM,
                                   edgeLeft = ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT, edgeRight = ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT,
                                   everyEdge = edgeTop | edgeBottom | edgeLeft | edgeRight;

    LayerWindow(Host& host, wl_output* output, zwlr_layer_shell_v1_layer layer, const char* name);
    // Which edges it holds on to, and its size: 0 is as far as the edges are apart. It lies over everything and keeps
    // no room for itself.
    void place(std::uint32_t edges, float width = 0, float height = 0);
    // The first commit, once anchors and sizes are set.
    void map();

    // The size the compositor gives it; 0 leaves it to us.
    virtual void resized(int width, int height) { configured(width, height); }
    // The compositor took it away. `gone_` is set unless this says otherwise.
    virtual void closed() { gone_ = true; }

    // All keys come here, or none do.
    void takeKeyboard(bool take);

    // Only these rectangles take the pointer.
    void setInput(const std::vector<Rect>& areas);
    Rect whole() const { return {0, 0, static_cast<float>(width_), static_cast<float>(height_)}; }

    // Hyprland tells of a click anywhere else. Nothing happens where it cannot, or while it does so already.
    void grabFocus();
    void endGrab();
    // Such a click came. Not in the first moments, when the compositor is only settling, and not while the
    // pointer is on the window, as onPanel() knows it.
    virtual void clickedElsewhere() {}
    virtual bool onPanel() const { return pointer_ && !outsidePanels(); }

    // Draws a picture whole inside a box, whatever its shape.
    static Rect fitted(const Rect& box, const Image& image);

    zwlr_layer_surface_v1* layer_ = nullptr;

private:
    hyprland_focus_grab_v1* grab_ = nullptr;
    std::chrono::steady_clock::time_point grabStart_{};
    std::vector<Rect> input_;
    bool inputSet_ = false;
};
