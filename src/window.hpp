#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

#include "protocols.hpp"
#include "scene.hpp"
#include "target.hpp"
#include "ui.hpp"

class Host;
class Renderer;

// What everything the shell shows is made of: a surface with its scale, a loop that draws a frame only while
// something moves or has changed, and the control under the pointer. What kind of surface it is (beside the
// windows, on the lock screen, an ordinary window) comes from the classes made from it: LayerWindow for most.
//
// A frame is: advance(), layout(), laidOut(), moving(), and then the scene is drawn.
class Window : public PointerTarget {
public:
    float scale() const { return static_cast<float>(scale120_) / 120; }  // real pixels to a logical one
    ~Window() override;
    Window(const Window&) = delete;
    Window& operator=(const Window&) = delete;

    wl_surface* surface() const { return surface_; }
    // Draws now, or after the frame that is on its way.
    virtual void requestRedraw();

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool) override {}
    void pointerSecondary() override {}
    void pointerMiddle() override {}
    void pointerScrolled(int) override {}
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

protected:
    struct Point {
        float x, y;
    };

    explicit Window(Host& host);

    // ---- What a window says about itself ----

    // Moves what moves. 0 seconds in the first frame after a rest.
    virtual void advance(float /*seconds*/) {}
    // What to draw, in logical pixels of the surface.
    virtual Scene layout(Renderer& renderer) = 0;
    // The new scene is there: the time for the input region and the like, which are shown with the frame.
    virtual void laidOut() {}
    // Whether there is more to come, apart from the controls' own motion.
    virtual bool moving() const { return false; }
    // What lies under the scene: a wallpaper, a frozen picture.
    virtual void underlay(Renderer&) {}
    // Nothing to see: one clear pixel is stretched over the surface instead of a buffer of its size.
    virtual bool blank() const { return false; }
    // What is under the pointer now that things have moved; nothing to leave the hover as it is.
    virtual std::optional<Control> under() const;
    // The parts of the buffer that changed (x, y, width, height from the bottom left); empty for all of it.
    virtual std::vector<EGLint> damage() { return {}; }
    virtual void scaleChanged() {}

    // ---- For the kinds of surface ----

    // The compositor has said how large it is, which is when drawing may start.
    void configured(int width, int height);
    // Lets go of everything but the surface itself, in the order the protocols want: whatever gives the
    // surface its role goes after this and before the surface.
    void release();

    // Whether the pointer is known to be outside all of the scene's panels.
    bool outsidePanels() const;

    Host& host_;
    wl_surface* surface_ = nullptr;
    int width_ = 0, height_ = 0;              // logical pixels
    int bufferWidth_ = 0, bufferHeight_ = 0;  // real ones
    std::uint32_t scale120_ = 120;            // in 1/120ths, so 150 means 1.25
    Interaction ui_;
    Scene scene_;  // the frame on screen, which also says what a click hits
    std::optional<Point> pointer_;
    bool configured_ = false;
    bool drawn_ = false;      // at least one frame has been shown
    bool animating_ = false;  // the last frame was not the end of it
    bool gone_ = false;       // the compositor took the surface away: nothing is drawn any more

private:
    void draw();
    void paint(Renderer& renderer) const;
    void setScale(std::uint32_t scale120);

    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    bool dirty_ = false;
    std::chrono::steady_clock::time_point lastFrame_{};
};
