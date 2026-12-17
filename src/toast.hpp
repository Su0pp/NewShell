#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The toasts: new notifications that slide in beside the bar, on the monitor
// that has the focus. A layer-shell surface covers that edge, but only the
// cards take input. It exists while any toast shows or is leaving.
class Toasts : public PointerTarget {
public:
    Toasts(App& app, wl_output* output, std::string outputName);
    ~Toasts() override;
    Toasts(const Toasts&) = delete;
    Toasts& operator=(const Toasts&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }

    void requestRedraw();
    // Every toast leaves, as when the control centre opens.
    void hideAll();
    // Nothing left to show: its owner deletes it.
    bool finished() const;

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    void pointerMiddle() override {}
    void pointerScrolled(int) override {}
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    struct Card {
        NotificationView note;
        Spring present{theme::springSpatial};
        bool leaving = false;
    };

    void draw();
    void sync();
    void setInputRegion();
    void activate(const Control& clicked);
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1* layerSurface);
    static void onPreferredBufferScale(void* data, wl_surface* surface, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1* object,
                                  std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t time);

    App& app_;
    std::string outputName_;

    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;

    int width_ = 0;
    int height_ = 0;
    std::uint32_t scale120_ = 120;
    bool dirty_ = false;
    bool animating_ = false;
    bool drawn_ = false;
    bool hidden_ = false;
    bool gone_ = false;  // the compositor took the surface away
    std::chrono::steady_clock::time_point lastFrame_;

    struct Point {
        float x, y;
    };

    Interaction ui_;
    Scene scene_;
    std::optional<Point> pointer_;
    std::vector<Card> cards_;
    std::uint64_t revision_ = ~std::uint64_t{0};
};
