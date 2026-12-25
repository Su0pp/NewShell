#pragma once

#include <EGL/egl.h>

#include <cstdint>

#include "protocols.hpp"
#include "target.hpp"

class App;
struct Output;

// An invisible surface over a whole monitor that takes a click while a bar popup is open, so
// that a click anywhere closes the popup. The bar's own surface is only a strip, and clicks
// beyond it would otherwise rest on Hyprland's focus grab alone. The strip itself is left out
// of the catcher: there the bar decides what a click means.
class Catcher : public PointerTarget {
public:
    Catcher(App& app, Output& output);
    ~Catcher() override;
    Catcher(const Catcher&) = delete;
    Catcher& operator=(const Catcher&) = delete;

    int width() const { return width_; }
    const wl_surface* surface() const { return surface_; }
    // Listens to clicks everywhere but on the bar's strip: `width` by `height` logical pixels,
    // `margin` in from the monitor's sides and from its top or bottom edge; or to none.
    void setActive(bool active, bool atBottom, int margin, int width, int height);

    bool pointerMoved(float, float) override { return false; }
    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    void pointerMiddle() override;
    void pointerScrolled(int) override {}
    void pointerLeft() override {}
    bool overClickable() const override { return false; }

private:
    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1*);
    void applyRegion();
    void paint();

    App& app_;
    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    struct wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    int width_ = 0, height_ = 0;
    bool active_ = false;
    bool atBottom_ = false;
    int margin_ = 0, bandWidth_ = 0, bandHeight_ = 0;
};
