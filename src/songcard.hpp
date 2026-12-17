#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The card that announces a new song: it slides in beside the bar, on the
// monitor that has the focus, stays a few seconds (while the pointer is on it,
// as long as that lasts) and slides away. Only the card takes input.
class SongCard : public PointerTarget {
public:
    SongCard(App& app, wl_output* output, std::string outputName);
    ~SongCard() override;
    SongCard(const SongCard&) = delete;
    SongCard& operator=(const SongCard&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }

    // A new song: shown again from the start of its time.
    void restart();
    // It slides away now.
    void hide();
    bool finished() const;
    // Milliseconds until it has to leave, or -1.
    int timeout() const;
    // Called when the event loop wakes up: starts the leaving when the time is up.
    void tick();
    void requestRedraw();
    // Asks for a redraw at the next turn of the event loop. For callers that may
    // be in the middle of drawing something else, which must keep its EGL surface.
    void invalidate() { pending_ = true; }

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override { hide(); requestRedraw(); }
    void pointerMiddle() override {}
    void pointerScrolled(int) override {}
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    void draw();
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
    bool leaving_ = false;
    bool pending_ = false;
    bool gone_ = false;  // the compositor took the surface away
    std::chrono::steady_clock::time_point lastFrame_;
    std::chrono::steady_clock::time_point until_;

    struct Point {
        float x, y;
    };

    Interaction ui_;
    Scene scene_;
    std::optional<Point> pointer_;
    Spring present_{theme::springSpatial};
    std::uint64_t coverId_ = ~std::uint64_t{0};
    std::shared_ptr<const Image> blurred_;
    std::optional<CoverTint> tint_;
};
