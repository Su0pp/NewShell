#pragma once

#include <EGL/egl.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "art.hpp"
#include "colour.hpp"
#include "keys.hpp"
#include "protocols.hpp"
#include "scene.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The colour picker on one monitor: a still picture of it with a magnifier that follows the pointer.
// There is one on every monitor, so the pointer can go to any of them.
class Picker : public PointerTarget {
public:
    // Starts out invisible, only hiding the mouse cursor, so that the cursor is not in the picture
    // that show() is given.
    Picker(App& app, wl_output* output, std::string outputName);
    void show(std::shared_ptr<const Image> frozen);
    ~Picker() override;
    Picker(const Picker&) = delete;
    Picker& operator=(const Picker&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }
    bool pointed() const { return pointer_.has_value(); }
    // The arrow keys move by one pixel, Enter takes the colour.
    void typed(const KeyPress& press);

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    void pointerMiddle() override {}
    void pointerScrolled(int steps) override;
    void pointerLeft() override;
    bool overClickable() const override { return false; }
    bool hidesCursor() const override { return !frozen_; }
    void requestRedraw();

private:
    void draw();
    void take();
    Colour at(int x, int y) const;
    int column() const;  // the picture's pixel under the pointer
    int row() const;
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial, std::uint32_t width,
                            std::uint32_t height);
    static void onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t);

    App& app_;
    std::string outputName_;
    std::shared_ptr<const Image> frozen_;
    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    int width_ = 0, height_ = 0;
    std::uint32_t scale120_ = 120;
    bool dirty_ = false;
    Interaction ui_;
    std::optional<std::pair<float, float>> pointer_;
    int across_ = 11;  // how many pixels the magnifier shows, always odd
};
