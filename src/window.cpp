#include "window.hpp"

#include <algorithm>
#include <stdexcept>

#include <wayland-egl.h>

#include "host.hpp"

Window::Window(Host& host) : host_(host) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        // Whole scales, only used when the compositor has no fractional ones.
        .preferred_buffer_scale =
            [](void* data, wl_surface*, std::int32_t factor) {
                auto& self = *static_cast<Window*>(data);
                if (!self.fractionalScale_) self.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
            },
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const wp_fractional_scale_v1_listener fractionalListener = {
        .preferred_scale = [](void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
            static_cast<Window*>(data)->setScale(scale120);
        },
    };
    surface_ = wl_compositor_create_surface(host_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (host_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(host_.viewporter(), surface_);
        if (host_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(host_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }
}

Window::~Window() {
    release();
    if (surface_) wl_surface_destroy(surface_);
}

void Window::release() {
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) host_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    frame_ = nullptr;
    eglSurface_ = EGL_NO_SURFACE;
    window_ = nullptr;
    fractionalScale_ = nullptr;
    viewport_ = nullptr;
}

void Window::configured(int width, int height) {
    if (width > 0) width_ = width;
    if (height > 0) height_ = height;
    configured_ = true;
    // It must be answered right away, even if a frame is on its way.
    draw();
}

void Window::requestRedraw() {
    if (frame_) dirty_ = true;
    else draw();
}

void Window::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    scaleChanged();
    requestRedraw();
}

bool Window::pointerMoved(float x, float y) {
    pointer_ = {x, y};
    const Control control = scene_.controlAt(x, y);
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    requestRedraw();
    return true;
}

void Window::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    requestRedraw();
}

std::optional<Control> Window::under() const {
    if (!pointer_) return std::nullopt;
    return scene_.controlAt(pointer_->x, pointer_->y);
}

bool Window::outsidePanels() const {
    if (!pointer_) return false;
    return std::ranges::none_of(scene_.popupPanels, [&](const Rect& panel) {
        return pointer_->x >= panel.x && pointer_->x < panel.x + panel.width && pointer_->y >= panel.y &&
               pointer_->y < panel.y + panel.height;
    });
}

void Window::draw() {
    if (!configured_ || gone_ || width_ <= 0 || height_ <= 0) return;
    const bool empty = viewport_ && blank();
    // The buffer's size in real pixels, rounded half up as fractional-scale wants it.
    bufferWidth_ = empty ? 1 : static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    bufferHeight_ = empty ? 1 : static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);
    if (viewport_) wp_viewport_set_destination(viewport_, width_, height_);
    else wl_surface_set_buffer_scale(surface_, static_cast<int>(scale120_ / 120));
    if (!window_) {
        window_ = wl_egl_window_create(surface_, bufferWidth_, bufferHeight_);
        if (!window_) throw std::runtime_error("wl_egl_window_create failed");
        eglSurface_ = host_.egl().createSurface(window_);
    } else {
        // Before the surface is made current: the driver may pick the next buffer then, and it must already
        // have the new size.
        wl_egl_window_resize(window_, bufferWidth_, bufferHeight_, 0, 0);
    }
    host_.egl().makeCurrent(eglSurface_);
    static const wl_callback_listener frameListener = {
        .done = [](void* data, wl_callback* callback, std::uint32_t) {
            auto& self = *static_cast<Window*>(data);
            wl_callback_destroy(callback);
            self.frame_ = nullptr;
            // Nothing changed means nothing is drawn: a window at rest costs nothing.
            if (self.dirty_) self.draw();
        },
    };
    if (frame_) wl_callback_destroy(frame_);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    dirty_ = false;

    // Capped, so that a stalled or hidden monitor does not make motion jump.
    const auto now = std::chrono::steady_clock::now();
    const float seconds =
        animating_ ? std::min(std::chrono::duration<float>(now - lastFrame_).count(), 0.05f) * theme::motionSpeed : 0.0f;
    lastFrame_ = now;
    if (seconds > 0) ui_.advance(seconds);
    advance(seconds);

    Renderer& renderer = host_.renderer();
    scene_ = layout(renderer);
    laidOut();
    // Things move under a pointer that does not.
    if (const std::optional<Control> beneath = under(); beneath && *beneath != ui_.hovered()) {
        ui_.hover(*beneath);
        if (host_.input()) host_.input()->updateCursor();
    }
    animating_ = ui_.moving() || moving();

    // Another window may have been drawn because of what happened here.
    if (eglGetCurrentSurface(EGL_DRAW) != eglSurface_) host_.egl().makeCurrent(eglSurface_);
    renderer.begin(width_, height_, bufferWidth_, bufferHeight_);
    if (!empty) {
        underlay(renderer);
        paint(renderer);
    }
    const std::vector<EGLint> changed = damage();
    host_.egl().swap(eglSurface_, changed);  // also commits the surface
    drawn_ = true;
    dirty_ = dirty_ || animating_;
}

void Window::paint(Renderer& renderer) const {
    const auto rest = [&](const auto& layer) {
        for (const Wave& w : layer.waves)
            renderer.wave(w.x, w.y, w.width, w.amplitude, w.wavelength, w.phase, w.thickness, w.color);
        for (const Picture& picture : layer.pictures)
            if (picture.image) renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
        for (const Label& label : layer.labels) renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    };
    const auto whole = [&](const Layer& layer) {
        for (const Shape& shape : layer.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
        rest(layer);
    };
    // The bar's blurred cover lies between its shapes.
    for (std::size_t i = 0; i <= scene_.shapes.size(); ++i) {
        if (scene_.backdrop && i == std::min(scene_.backdropAt, scene_.shapes.size())) {
            renderer.picture(scene_.backdropRect, scene_.backdropRadius, *scene_.backdrop, scene_.backdropOpacity, true);
            theme::Color shade = scene_.backdropShade;
            shade.a *= scene_.backdropOpacity;
            renderer.roundedRect(scene_.backdropRect, scene_.backdropRadius, shade);
        }
        if (i < scene_.shapes.size()) renderer.roundedRect(scene_.shapes[i].rect, scene_.shapes[i].radii, scene_.shapes[i].color);
    }
    rest(scene_);
    whole(scene_.status);
    whole(scene_.deviceList);
    // A list that scrolls is cut off at its box.
    if (scene_.listClip.width > 0) renderer.clip(scene_.listClip);
    whole(scene_.list);
    if (scene_.listClip.width > 0) renderer.unclip();
    whole(scene_.top);
    whole(scene_.over);
}
