#include "layer.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include <wayland-egl.h>

#include "app.hpp"

LayerWindow::LayerWindow(App& app, wl_output* output, zwlr_layer_shell_v1_layer layer, const char* name) : app_(app) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        .preferred_buffer_scale =
            [](void* data, wl_surface*, std::int32_t factor) {
                auto& self = *static_cast<LayerWindow*>(data);
                if (!self.fractionalScale_) self.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
            },
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure =
            [](void* data, zwlr_layer_surface_v1* surface, std::uint32_t serial, std::uint32_t width, std::uint32_t height) {
                auto& self = *static_cast<LayerWindow*>(data);
                zwlr_layer_surface_v1_ack_configure(surface, serial);
                if (width) self.width_ = static_cast<int>(width);
                if (height) self.height_ = static_cast<int>(height);
                self.draw();
            },
        .closed = [](void* data, zwlr_layer_surface_v1*) { static_cast<LayerWindow*>(data)->gone_ = true; },
    };
    static const wp_fractional_scale_v1_listener fractionalListener = {
        .preferred_scale = [](void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
            static_cast<LayerWindow*>(data)->setScale(scale120);
        },
    };
    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }
    layer_ = zwlr_layer_shell_v1_get_layer_surface(app_.layerShell(), surface_, output, layer, name);
    zwlr_layer_surface_v1_add_listener(layer_, &layerListener, this);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
}

LayerWindow::~LayerWindow() {
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layer_) zwlr_layer_surface_v1_destroy(layer_);
    if (surface_) wl_surface_destroy(surface_);
}

void LayerWindow::map() { wl_surface_commit(surface_); }

void LayerWindow::requestRedraw() {
    if (frame_) dirty_ = true;
    else draw();
}

void LayerWindow::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void LayerWindow::setInput(const std::vector<Rect>& areas) {
    const auto same = [](const Rect& a, const Rect& b) {
        return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    };
    if (inputSet_ && std::ranges::equal(areas, input_, same)) return;
    input_ = areas;
    inputSet_ = true;
    wl_region* region = wl_compositor_create_region(app_.compositor());
    for (const Rect& area : areas) {
        const int x = static_cast<int>(std::floor(area.x)), y = static_cast<int>(std::floor(area.y));
        wl_region_add(region, x, y, static_cast<int>(std::ceil(area.x + area.width)) - x,
                      static_cast<int>(std::ceil(area.y + area.height)) - y);
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

Rect LayerWindow::fitted(const Rect& box, const Image& image) {
    const float w = static_cast<float>(std::max(1, image.size));
    const float h = static_cast<float>(image.height > 0 ? image.height : std::max(1, image.size));
    const float scale = std::min(box.width / w, box.height / h);
    return {box.x + (box.width - w * scale) / 2, box.y + (box.height - h * scale) / 2, w * scale, h * scale};
}

bool LayerWindow::pointerMoved(float x, float y) {
    if (pointer_ && (pointer_->first != x || pointer_->second != y)) moved_ = true;
    pointer_ = {x, y};
    const Control control = scene_.controlAt(x, y);
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    requestRedraw();
    return true;
}

void LayerWindow::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    requestRedraw();
}

void LayerWindow::draw() {
    if (width_ <= 0 || height_ <= 0 || gone_) return;
    const bool empty = viewport_ && blank();
    const int bufferWidth = empty ? 1 : static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    const int bufferHeight = empty ? 1 : static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);
    if (viewport_) wp_viewport_set_destination(viewport_, width_, height_);
    else wl_surface_set_buffer_scale(surface_, static_cast<int>(scale120_ / 120));
    if (!window_) {
        window_ = wl_egl_window_create(surface_, bufferWidth, bufferHeight);
        if (!window_) throw std::runtime_error("wl_egl_window_create failed");
        eglSurface_ = app_.egl().createSurface(window_);
    } else {
        wl_egl_window_resize(window_, bufferWidth, bufferHeight, 0, 0);
    }
    app_.egl().makeCurrent(eglSurface_);
    static const wl_callback_listener frameListener = {
        .done = [](void* data, wl_callback* callback, std::uint32_t) {
            auto& self = *static_cast<LayerWindow*>(data);
            wl_callback_destroy(callback);
            self.frame_ = nullptr;
            if (self.dirty_) self.draw();
        },
    };
    if (frame_) wl_callback_destroy(frame_);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    dirty_ = false;

    const auto now = std::chrono::steady_clock::now();
    const float seconds =
        animating_ ? std::min(std::chrono::duration<float>(now - lastFrame_).count(), 0.05f) * theme::motionSpeed : 0.0f;
    lastFrame_ = now;
    if (seconds > 0) ui_.advance(seconds);
    const bool more = advance(seconds);

    Renderer& renderer = app_.renderer();
    scene_ = layout(renderer);
    if (pointer_) {
        const Control under = scene_.controlAt(pointer_->first, pointer_->second);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    animating_ = more || ui_.moving();
    drawn();

    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    const auto paint = [&](const std::vector<Shape>& shapes, const std::vector<Picture>& pictures, const std::vector<Label>& labels) {
        for (const Shape& shape : shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
        for (const Picture& picture : pictures)
            if (picture.image) renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
        for (const Label& label : labels) renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    };
    if (!empty) {
    paint(scene_.shapes, scene_.pictures, scene_.labels);
    // A list that scrolls is cut off at its box.
    if (scene_.listClip.width > 0) renderer.clip(scene_.listClip);
    paint(scene_.list.shapes, scene_.list.pictures, scene_.list.labels);
    if (scene_.listClip.width > 0) renderer.unclip();
    paint(scene_.top.shapes, scene_.top.pictures, scene_.top.labels);
    }
    app_.egl().swap(eglSurface_, {});
    dirty_ = dirty_ || animating_;
}
