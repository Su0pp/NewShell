#include "catcher.hpp"

#include <GLES3/gl3.h>
#include <wayland-egl.h>

#include <cstdlib>
#include <stdexcept>

#include "app.hpp"

Catcher::Catcher(App& app, Output& output) : app_(app) {
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure = onConfigure,
        .closed = onClosed,
    };
    surface_ = wl_compositor_create_surface(app_.compositor());
    if (app_.viewporter()) viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(
        app_.layerShell(), surface_, output.handle, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "newshell-catcher");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(layerSurface_, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);  // lies over bars, takes no room
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    // Until a popup opens it takes no input at all.
    wl_region* none = wl_compositor_create_region(app_.compositor());
    wl_surface_set_input_region(surface_, none);
    wl_region_destroy(none);
    wl_surface_commit(surface_);
}

Catcher::~Catcher() {
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Catcher::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                          std::uint32_t width, std::uint32_t height) {
    auto& catcher = *static_cast<Catcher*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    catcher.width_ = static_cast<int>(width);
    catcher.height_ = static_cast<int>(height);
    catcher.paint();
    catcher.applyRegion();
}

void Catcher::onClosed(void* data, zwlr_layer_surface_v1*) {
    auto& catcher = *static_cast<Catcher*>(data);
    // The monitor went away; nothing is drawn or heard any more.
    catcher.width_ = catcher.height_ = 0;
}

// A one pixel buffer, clear and stretched over the monitor.
void Catcher::paint() {
    if (width_ <= 0 || height_ <= 0) return;
    if (viewport_) wp_viewport_set_destination(viewport_, width_, height_);
    if (!window_) {
        window_ = wl_egl_window_create(surface_, 1, 1);
        if (!window_) throw std::runtime_error("wl_egl_window_create failed");
        eglSurface_ = app_.egl().createSurface(window_);
    }
    app_.egl().makeCurrent(eglSurface_);
    glViewport(0, 0, 1, 1);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
    app_.egl().swap(eglSurface_);  // also commits the surface
}

void Catcher::setActive(bool active, bool atBottom, int margin, int width, int height) {
    static const bool off = std::getenv("NEWSHELL_NO_CATCHER") != nullptr;  // to compare with the old behaviour
    if (off) active = false;
    if (active == active_ && atBottom == atBottom_ && margin == margin_ && width == bandWidth_ &&
        height == bandHeight_)
        return;
    active_ = active;
    atBottom_ = atBottom;
    margin_ = margin, bandWidth_ = width, bandHeight_ = height;
    applyRegion();
}

void Catcher::applyRegion() {
    if (width_ <= 0 || height_ <= 0) return;
    wl_region* region = wl_compositor_create_region(app_.compositor());
    if (active_) {
        wl_region_add(region, 0, 0, width_, height_);
        const int y = atBottom_ ? height_ - margin_ - bandHeight_ : margin_;
        wl_region_subtract(region, margin_, y, bandWidth_, bandHeight_);
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
    wl_surface_commit(surface_);
}

// Any click that reaches it closes what is open.
void Catcher::pointerButton(bool pressed) {
    if (pressed) app_.dismissPopups();
}
void Catcher::pointerSecondary() { app_.dismissPopups(); }
void Catcher::pointerMiddle() { app_.dismissPopups(); }
