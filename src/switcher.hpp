#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "keys.hpp"
#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The wallpaper switcher: a layer-shell surface along the bottom of a monitor with a
// carousel of the pictures in the wallpaper folder. Type to search, arrow keys or the wheel to
// move, Enter or a click on the middle picture to set it, Escape to leave.
class Switcher : public PointerTarget {
public:
    Switcher(App& app, wl_output* output, std::string outputName, std::vector<std::string> monitors);
    ~Switcher() override;
    Switcher(const Switcher&) = delete;
    Switcher& operator=(const Switcher&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }

    void requestRedraw();
    // Slides away. Whoever owns the switcher deletes it once finished() is true.
    void close();
    // Escape: a search first, then the switcher.
    void dismiss();
    void typed(const KeyPress& press);
    // A thumbnail arrived.
    void thumbnailsChanged() { requestRedraw(); }
    bool isOpen() const { return open_; }
    bool finished() const { return !open_ && slide_.value() <= 0.002f && drawn_; }

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override {}
    void pointerMiddle() override {}
    void pointerScrolled(int steps) override;
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    struct Point {
        float x, y;
    };

    void draw();
    void advanceAnimations();
    SwitcherState gather();
    void refilter();
    void select(int index);
    void apply();
    void shuffle();
    void activate(const Control& clicked);
    std::string targetMonitor() const;  // empty for all of them
    bool outsidePanel() const;
    void setInputRegion();
    void syncGrab();
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1* layerSurface);
    static void onPreferredBufferScale(void* data, wl_surface* surface, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1* object,
                                  std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t time);
    static void onGrabCleared(void* data, hyprland_focus_grab_v1* grab);

    App& app_;
    std::string outputName_;
    std::vector<std::string> monitors_;

    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    hyprland_focus_grab_v1* grab_ = nullptr;
    std::chrono::steady_clock::time_point grabStart_{};
    bool grabTried_ = false;

    int width_ = 0;
    int height_ = 0;
    std::uint32_t scale120_ = 120;
    bool dirty_ = false;
    bool animating_ = false;
    bool drawn_ = false;
    bool open_ = true;
    std::chrono::steady_clock::time_point lastFrame_;

    Interaction ui_;
    Scene scene_;
    std::optional<Point> pointer_;
    Spring slide_{theme::springSpatial};
    Spring position_{theme::springSpatial};

    std::string query_;
    bool allSelected_ = false;  // Ctrl+A: the next key replaces the whole search text
    std::vector<std::size_t> shown_;  // indices into the folder's list that match the search
    int index_ = 0;                   // in shown_
    std::string target_;              // a monitor's name, or "all"
    std::map<std::string, std::string> active_;  // monitor -> the picture it shows
    std::uint32_t seed_ = 0;
};
