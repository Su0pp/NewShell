#include "picker.hpp"

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "app.hpp"
#include "settings.hpp"

void Picker::show(std::shared_ptr<const Image> frozen) {
    frozen_ = std::move(frozen);
    if (app_.input()) app_.input()->updateCursor();
    requestRedraw();
}

Picker::Picker(App& app, wl_output* output, std::string outputName) : app_(app), outputName_(std::move(outputName)) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        .preferred_buffer_scale = onPreferredBufferScale,
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure = onConfigure, .closed = [](void* data, zwlr_layer_surface_v1*) { static_cast<Picker*>(data)->app_.closePicker(); }};
    static const wp_fractional_scale_v1_listener fractionalListener = {.preferred_scale = onFractionalScale};
    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }
    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(app_.layerShell(), surface_, output,
                                                          ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "capture");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(layerSurface_, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    wl_surface_commit(surface_);
}

Picker::~Picker() {
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Picker::requestRedraw() {
    if (frame_) dirty_ = true;
    else draw();
}

int Picker::column() const {
    const int width = frozen_->size;
    return std::clamp(static_cast<int>(std::floor(pointer_->first * static_cast<float>(width) / static_cast<float>(width_))), 0, width - 1);
}

int Picker::row() const {
    const int height = frozen_->height ? frozen_->height : frozen_->size;
    return std::clamp(static_cast<int>(std::floor(pointer_->second * static_cast<float>(height) / static_cast<float>(height_))), 0, height - 1);
}

Colour Picker::at(int x, int y) const {
    const int width = frozen_->size, height = frozen_->height ? frozen_->height : frozen_->size;
    if (x < 0 || y < 0 || x >= width || y >= height) return {};
    const unsigned char* p = &frozen_->pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4];
    return {p[0], p[1], p[2]};
}

void Picker::take() {
    if (!pointer_ || !frozen_ || width_ <= 0) return;
    app_.pickedColour(at(column(), row()));
}

void Picker::typed(const KeyPress& press) {
    if (press.kind == KeyPress::Kind::Enter) {
        take();
        return;
    }
    if (width_ <= 0 || !frozen_) return;
    if (!pointer_) pointer_ = {static_cast<float>(width_) / 2, static_cast<float>(height_) / 2};
    // One pixel of the picture, which on a scaled monitor is less than one of the surface's.
    const float step = static_cast<float>(width_) / static_cast<float>(frozen_->size) * (press.shift ? 10.0f : 1.0f);
    float x = pointer_->first, y = pointer_->second;
    switch (press.kind) {
        case KeyPress::Kind::Left: x -= step; break;
        case KeyPress::Kind::Right: x += step; break;
        case KeyPress::Kind::Up: y -= step; break;
        case KeyPress::Kind::Down: y += step; break;
        default: return;
    }
    pointer_ = {std::clamp(x, 0.0f, static_cast<float>(width_) - 0.01f), std::clamp(y, 0.0f, static_cast<float>(height_) - 0.01f)};
    requestRedraw();
}

bool Picker::pointerMoved(float x, float y) {
    pointer_ = {x, y};
    requestRedraw();
    return false;
}

void Picker::pointerLeft() {
    pointer_.reset();
    requestRedraw();
}

void Picker::pointerButton(bool pressed) {
    if (pressed) take();
}

void Picker::pointerSecondary() { app_.closePicker(); }

void Picker::pointerScrolled(int steps) {
    across_ = std::clamp(across_ + 2 * steps, 5, 21);
    requestRedraw();
}

void Picker::draw() {
    if (width_ <= 0 || height_ <= 0) return;
    const int bufferWidth = static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    const int bufferHeight = static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);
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
    static const wl_callback_listener frameListener = {.done = onFrame};
    if (frame_) wl_callback_destroy(frame_);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    dirty_ = false;

    PickerState state;
    if (pointer_ && frozen_) {
        state.shown = true;
        state.x = pointer_->first;
        state.y = pointer_->second;
        state.across = across_;
        const int cx = column(), cy = row(), half = across_ / 2;
        const Colour middle = at(cx, cy);
        for (int y = -half; y <= half; ++y)
            for (int x = -half; x <= half; ++x) {
                const Colour c = at(cx + x, cy + y);
                state.pixels.push_back({static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f, static_cast<float>(c.b) / 255.0f, 1});
            }
        state.code = middle.written(Settings::get().colorFormat());
    }
    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    if (frozen_) renderer.picture({0, 0, static_cast<float>(width_), static_cast<float>(height_)}, 0.0f, *frozen_, 1.0f, false);
    const Scene scene = layoutPicker(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    for (const Shape& shape : scene.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Label& label : scene.labels) renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
}

void Picker::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Picker::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial, std::uint32_t width,
                         std::uint32_t height) {
    auto& picker = *static_cast<Picker*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    picker.width_ = static_cast<int>(width);
    picker.height_ = static_cast<int>(height);
    picker.draw();
}

void Picker::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& picker = *static_cast<Picker*>(data);
    if (!picker.fractionalScale_) picker.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Picker::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Picker*>(data)->setScale(scale120);
}

void Picker::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& picker = *static_cast<Picker*>(data);
    wl_callback_destroy(callback);
    picker.frame_ = nullptr;
    if (picker.dirty_) picker.draw();
}
