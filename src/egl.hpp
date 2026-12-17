#pragma once

// wayland-egl.h comes first so the EGL headers pick the Wayland types.
#include <wayland-egl.h>

#include <EGL/egl.h>
#include <EGL/eglext.h>

#include <span>

// One EGL display and OpenGL ES context, shared by every surface.
class Egl {
public:
    explicit Egl(wl_display* display);
    ~Egl();
    Egl(const Egl&) = delete;
    Egl& operator=(const Egl&) = delete;

    EGLDisplay display() const { return display_; }
    EGLSurface createSurface(wl_egl_window* window) const;
    void destroySurface(EGLSurface surface) const;
    void makeCurrent(EGLSurface surface) const;
    // The context made current with no surface (for GL calls outside any drawing); false when the driver cannot.
    bool makeCurrentSurfaceless() const;
    // Shows the new frame. `damage` lists the rectangles that changed (x, y,
    // width, height from the bottom left); empty means all of it.
    void swap(EGLSurface surface, std::span<const EGLint> damage = {}) const;

private:
    void release();

    EGLDisplay display_ = EGL_NO_DISPLAY;
    EGLConfig config_ = nullptr;
    EGLContext context_ = EGL_NO_CONTEXT;
    PFNEGLSWAPBUFFERSWITHDAMAGEKHRPROC swapWithDamage_ = nullptr;  // optional
};
