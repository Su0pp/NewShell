#include "songcard.hpp"

#include <wayland-egl.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "app.hpp"
#include "input.hpp"
#include "media.hpp"

namespace {

// Like the toasts: below the bar and its margin.
constexpr int edgeOffset = theme::barHeight + 2 * theme::barMargin - 4;
constexpr auto shownFor = std::chrono::milliseconds(3000);
constexpr std::uint32_t surfaceWidth = static_cast<std::uint32_t>(songCardWidth + 2 * songSurfaceMargin);
constexpr std::uint32_t surfaceHeight = static_cast<std::uint32_t>(songCardHeight + 2 * songSurfaceMargin);

}  // namespace

SongCard::SongCard(App& app, wl_output* output, std::string outputName)
    : app_(app), outputName_(std::move(outputName)) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        .preferred_buffer_scale = onPreferredBufferScale,
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure = onConfigure,
        .closed = onClosed,
    };
    static const wp_fractional_scale_v1_listener fractionalListener = {
        .preferred_scale = onFractionalScale,
    };

    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(
                app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }

    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(
        app_.layerShell(), surface_, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-song");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    const bool bottom = app_.atBottom();
    // Anchored to one edge only, so the compositor centres it along that edge.
    zwlr_layer_surface_v1_set_anchor(layerSurface_, bottom ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                                                           : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP);
    zwlr_layer_surface_v1_set_size(layerSurface_, surfaceWidth, surfaceHeight);
    zwlr_layer_surface_v1_set_margin(layerSurface_, bottom ? 0 : edgeOffset, 0,
                                     bottom ? edgeOffset : 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(surface_);
    until_ = std::chrono::steady_clock::now() + shownFor;
    present_.jump(0.0f);
    present_.setTarget(1.0f);
}

SongCard::~SongCard() {
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void SongCard::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void SongCard::restart() {
    until_ = std::chrono::steady_clock::now() + shownFor;
    if (leaving_) {
        leaving_ = false;
        present_.setTarget(1.0f);
        animating_ = true;
        lastFrame_ = std::chrono::steady_clock::now();
    }
    pending_ = true;
}

void SongCard::hide() {
    if (leaving_) return;
    leaving_ = true;
    present_.setTarget(0.0f);
    animating_ = true;
    lastFrame_ = std::chrono::steady_clock::now();
    pending_ = true;  // drawn by the event loop: hide() is also called while drawing
}

bool SongCard::finished() const {
    return gone_ || (drawn_ && leaving_ && present_.value() <= 0.01f && present_.resting());
}

int SongCard::timeout() const {
    if (pending_) return 0;
    if (leaving_ || gone_) return -1;
    // While the pointer is on it, it stays.
    if (pointer_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(
        until_ - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void SongCard::tick() {
    if (pending_) {
        pending_ = false;
        requestRedraw();
    }
    if (leaving_ || gone_ || pointer_) return;
    if (std::chrono::steady_clock::now() >= until_) hide();
}

void SongCard::draw() {
    if (width_ <= 0 || height_ <= 0) return;  // not configured yet

    const int bufferWidth = static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    const int bufferHeight = static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);
    if (viewport_) {
        wp_viewport_set_destination(viewport_, width_, height_);
    } else {
        wl_surface_set_buffer_scale(surface_, static_cast<int>(scale120_ / 120));
    }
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

    const auto now = std::chrono::steady_clock::now();
    if (animating_) {
        const float seconds =
            std::min(std::chrono::duration<float>(now - lastFrame_).count(), 0.05f) *
            theme::motionSpeed;
        ui_.advance(seconds);
        present_.step(seconds);
    }
    lastFrame_ = now;

    SongState state;
    state.atBottom = app_.atBottom();
    if (const Media* media = app_.media()) state.media = media->state();
    const Image* art = state.media.art.get();
    const std::uint64_t id = art ? art->id : 0;
    if (id != coverId_) {
        coverId_ = id;
        blurred_ = art ? blurredCover(*art) : nullptr;
        tint_ = art ? coverTint(*art) : std::nullopt;
    }
    state.blurred = blurred_;
    state.tint = tint_;
    state.present = present_.value();
    scene_ = layoutSong(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    setInputRegion();
    if (pointer_) {
        const Control under = scene_.controlAt(pointer_->x, pointer_->y);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    animating_ = ui_.moving() || !present_.resting();

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    for (const Layer* layer : {&scene_.status, &scene_.deviceList, &scene_.top}) {
        for (const Shape& shape : layer->shapes)
            renderer.roundedRect(shape.rect, shape.radii, shape.color);
        for (const Picture& picture : layer->pictures)
            renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
        for (const Label& label : layer->labels)
            renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    }
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void SongCard::setInputRegion() {
    wl_region* region = wl_compositor_create_region(app_.compositor());
    if (!leaving_ || present_.value() > 0.3f) {
        for (const Rect& card : scene_.pills) {
            wl_region_add(region, static_cast<int>(std::floor(card.x)),
                          static_cast<int>(std::floor(card.y)),
                          static_cast<int>(std::ceil(card.width)) + 1,
                          static_cast<int>(std::ceil(card.height)) + 1);
        }
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

bool SongCard::pointerMoved(float x, float y) {
    pointer_ = Point{x, y};
    const Control control = scene_.controlAt(x, y);
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    requestRedraw();
    return true;
}

void SongCard::pointerButton(bool pressed) {
    if (pressed) {
        ui_.press();
    } else {
        const Control clicked = ui_.release();
        activate(clicked);
    }
    requestRedraw();
}

void SongCard::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    // It stays a moment more after the pointer goes.
    until_ = std::max(until_, std::chrono::steady_clock::now() + std::chrono::milliseconds(1500));
    requestRedraw();
}

void SongCard::activate(const Control& clicked) {
    Media* media = app_.media();
    switch (clicked.kind) {
        case ControlKind::Previous: if (media) media->previous(); break;
        case ControlKind::Play: if (media) media->playPause(); break;
        case ControlKind::Next: if (media) media->next(); break;
        case ControlKind::SongCard: hide(); break;
        default: break;
    }
}

void SongCard::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void SongCard::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                           std::uint32_t width, std::uint32_t height) {
    auto& card = *static_cast<SongCard*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    card.width_ = width ? static_cast<int>(width) : static_cast<int>(surfaceWidth);
    card.height_ = height ? static_cast<int>(height) : static_cast<int>(surfaceHeight);
    card.animating_ = true;
    card.lastFrame_ = std::chrono::steady_clock::now();
    card.until_ = card.lastFrame_ + shownFor;
    card.draw();
}

void SongCard::onClosed(void* data, zwlr_layer_surface_v1*) {
    static_cast<SongCard*>(data)->gone_ = true;
}

void SongCard::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& card = *static_cast<SongCard*>(data);
    if (!card.fractionalScale_) card.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void SongCard::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<SongCard*>(data)->setScale(scale120);
}

void SongCard::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& card = *static_cast<SongCard*>(data);
    wl_callback_destroy(callback);
    card.frame_ = nullptr;
    if (card.dirty_) card.draw();
}
