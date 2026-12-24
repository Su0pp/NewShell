#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "keys.hpp"
#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The password prompt: a card in the middle of a dimmed monitor, shown while polkit waits for
// someone to prove who they are.
class Prompt : public PointerTarget {
public:
    Prompt(App& app, wl_output* output, std::string outputName);
    ~Prompt() override;
    Prompt(const Prompt&) = delete;
    Prompt& operator=(const Prompt&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }
    void requestRedraw();
    // The request changed: a wrong password shakes the card, another request starts over.
    void changed();
    void typed(const KeyPress& press);
    // Escape: the program asking is told no.
    void dismiss();
    void close();
    bool isOpen() const { return open_; }
    void reopen();
    bool finished() const { return gone_ || (!open_ && present_.value() <= 0.01f); }

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override {}
    void pointerMiddle() override {}
    void pointerScrolled(int) override {}
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    void draw();
    void submit();
    void wipe();
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1*);
    static void onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t);

    App& app_;
    std::string outputName_;
    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    int width_ = 0, height_ = 0;
    std::uint32_t scale120_ = 120;
    bool dirty_ = false, animating_ = false, open_ = true, gone_ = false;
    std::chrono::steady_clock::time_point lastFrame_;

    Interaction ui_;
    Scene scene_;
    std::optional<std::pair<float, float>> pointer_;
    Spring present_{theme::springSpatial};
    Spring shake_{theme::springSpatial};
    std::string answer_;
    bool revealed_ = false;
    std::string cookie_;  // whose prompt is shown
    int failures_ = 0;
    PromptState shown_;  // kept for the way out, when the request is gone already
};
