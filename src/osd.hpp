#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "ui.hpp"

class App;

// What the display shows.
struct OsdEvent {
    enum class Kind { Volume, Card };
    Kind kind = Kind::Card;
    std::string glyph, title, subtitle;
    float level = 0;     // volume: 1 is 100%
    bool muted = false;  // volume
    bool on = true;      // card: something that is on or off
    std::optional<theme::Color> swatch{};  // card: the tile shows this colour
};

// The on-screen display: a pill near the bottom edge of the focused monitor for volume changes,
// devices coming and going and the lock keys. It takes no input at all. It exists while it shows
// or is leaving.
class Osd {
public:
    Osd(App& app, wl_output* output, std::string outputName);
    ~Osd();
    Osd(const Osd&) = delete;
    Osd& operator=(const Osd&) = delete;

    const std::string& outputName() const { return outputName_; }
    // Shows it, or changes what it shows; the time starts again.
    void show(const OsdEvent& event);
    // Milliseconds until it starts to leave (-1: nothing to wait for).
    int timeout() const;
    // Starts it leaving when its time is up.
    void update();
    bool finished() const;
    void requestRedraw();

private:
    void draw();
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
    bool gone_ = false;  // the compositor took the surface away
    std::chrono::steady_clock::time_point lastFrame_;
    std::chrono::steady_clock::time_point hideAt_;

    Interaction ui_;
    Scene scene_;
    OsdEvent event_;
    Spring present_{theme::springSpatial};
    Spring bar_{theme::springSpatial};
    Spring level_{theme::springEffects};
};
