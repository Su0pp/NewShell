#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

#include "protocols.hpp"
#include "scene.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;
class Renderer;

// What every surface that lies on a monitor needs: the layer surface, its scale, a frame loop that only runs
// while something moves, and the control under the pointer. The dock, the desktop's icons and the context
// menu say what is on it.
class LayerWindow : public PointerTarget {
public:
    ~LayerWindow() override;
    LayerWindow(const LayerWindow&) = delete;
    LayerWindow& operator=(const LayerWindow&) = delete;

    wl_surface* surface() const { return surface_; }
    void requestRedraw();
    // The compositor took the surface away (its monitor is gone).
    bool gone() const { return gone_; }

    bool pointerMoved(float x, float y) override;
    void pointerLeft() override;
    void pointerSecondary() override {}
    void pointerMiddle() override {}
    void pointerScrolled(int) override {}
    bool overClickable() const override { return isClickable(ui_.hovered()); }

protected:
    LayerWindow(App& app, wl_output* output, zwlr_layer_shell_v1_layer layer, const char* name);
    // The first commit, once anchors and sizes are set.
    void map();

    // Moves what moves; true while there is more to come.
    virtual bool advance(float seconds) = 0;
    // What to draw, in logical pixels of the surface.
    virtual Scene layout(Renderer& renderer) = 0;
    // Nothing to see: one clear pixel is stretched over the surface instead of a buffer of its size.
    virtual bool blank() const { return false; }
    // Before the frame is shown: input regions and the like.
    virtual void drawn() {}

    // Only these rectangles take the pointer.
    void setInput(const std::vector<Rect>& areas);
    // Draws a picture whole inside a box, whatever its shape.
    static Rect fitted(const Rect& box, const Image& image);

    App& app_;
    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layer_ = nullptr;
    int width_ = 0, height_ = 0;
    std::uint32_t scale120_ = 120;
    Interaction ui_;
    Scene scene_;
    std::optional<std::pair<float, float>> pointer_;
    bool moved_ = false;  // the pointer has moved over it, not only been there

private:
    void draw();
    void setScale(std::uint32_t scale120);

    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    bool dirty_ = false, animating_ = false, gone_ = false;
    std::chrono::steady_clock::time_point lastFrame_{};
    std::vector<Rect> input_;
    bool inputSet_ = false;
};
