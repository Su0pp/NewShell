#include "osd.hpp"

#include <wayland-egl.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "app.hpp"

namespace {

using namespace std::chrono_literals;

constexpr auto showFor = 1800ms;
// Above a bottom bar, and a little off the edge otherwise.
constexpr int barClearance = theme::barHeight + 2 * theme::barMargin - 4;

}  // namespace

Osd::Osd(App& app, wl_output* output, std::string outputName)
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
        app_.layerShell(), surface_, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-osd");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layerSurface_, ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    zwlr_layer_surface_v1_set_size(layerSurface_, static_cast<std::uint32_t>(osdSurfaceWidth),
                                   static_cast<std::uint32_t>(osdSurfaceHeight));
    const int gap = app_.atBottom() ? barClearance + 14 : Settings::get().dock() != 0 ? 88 : 64;
    zwlr_layer_surface_v1_set_margin(layerSurface_, 0, 0, gap, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    // It never takes a click: everything goes through to what is below.
    wl_region* none = wl_compositor_create_region(app_.compositor());
    wl_surface_set_input_region(surface_, none);
    wl_region_destroy(none);
    wl_surface_commit(surface_);
}

Osd::~Osd() {
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Osd::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Osd::show(const OsdEvent& event) {
    const bool first = !drawn_ && event_.title.empty() && event_.glyph.empty() && present_.value() < 0.001f;
    const bool wasBar = event_.kind == OsdEvent::Kind::Volume;
    event_ = event;
    const bool isBar = event.kind == OsdEvent::Kind::Volume;
    if (isBar) {
        // A bar that was not on screen starts at its value instead of sliding to it.
        if (first || !wasBar || leaving_ || present_.value() < 0.5f) level_.jump(event.level);
        level_.setTarget(event.level);
    }
    if (first) bar_.jump(isBar ? 1.0f : 0.0f);
    bar_.setTarget(isBar ? 1.0f : 0.0f);
    leaving_ = false;
    present_.setTarget(1.0f);
    hideAt_ = std::chrono::steady_clock::now() + showFor;
    animating_ = true;
    lastFrame_ = std::chrono::steady_clock::now();
    requestRedraw();
}

int Osd::timeout() const {
    if (leaving_) return -1;
    const auto left =
        std::chrono::ceil<std::chrono::milliseconds>(hideAt_ - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void Osd::update() {
    if (leaving_ || std::chrono::steady_clock::now() < hideAt_) return;
    leaving_ = true;
    present_.setTarget(0.0f);
    animating_ = true;
    lastFrame_ = std::chrono::steady_clock::now();
    requestRedraw();
}

bool Osd::finished() const {
    return gone_ || (drawn_ && leaving_ && present_.resting() && present_.value() <= 0.01f);
}

void Osd::draw() {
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
            std::min(std::chrono::duration<float>(now - lastFrame_).count(), 0.05f) * theme::motionSpeed;
        ui_.advance(seconds);
        present_.step(seconds);
        bar_.step(seconds);
        level_.step(seconds);
    }
    lastFrame_ = now;

    Renderer& renderer = app_.renderer();
    OsdState state;
    state.atBottom = app_.atBottom();
    state.present = present_.value();
    state.bar = bar_.value();
    state.level = level_.value();
    state.muted = event_.muted;
    state.on = event_.on;
    state.swatch = event_.swatch;
    state.glyph = event_.glyph;
    // Long text is cut with "…" so the card stays inside its surface.
    const float room = osdSurfaceWidth - 24 - osdCardWidthFor(0, 0);
    const auto fitted = [&](const std::string& text, const TextStyle& style) {
        if (renderer.textWidth(text, style) <= room) return text;
        std::size_t keep = text.size();
        std::string cut;
        while (keep > 0) {
            --keep;
            while (keep > 0 && (static_cast<unsigned char>(text[keep]) & 0xc0) == 0x80) --keep;  // not inside a character
            cut = text.substr(0, keep) + "…";
            if (renderer.textWidth(cut, style) <= room) return cut;
        }
        return std::string("…");
    };
    state.title = fitted(event_.title, osdTitleStyle());
    state.subtitle = fitted(event_.subtitle, osdSubtitleStyle());
    if (event_.kind == OsdEvent::Kind::Volume) {
        state.percent = event_.muted ? "Muted" : std::to_string(percentOf(event_.level)) + "%";
        state.glyph = event_.glyph.empty() ? osdVolumeGlyph(event_.level, event_.muted) : event_.glyph;
    }
    state.cardWidth = osdCardWidthFor(renderer.textWidth(state.title, osdTitleStyle()),
                                      renderer.textWidth(state.subtitle, osdSubtitleStyle()));
    scene_ = layoutOsd(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    animating_ = !present_.resting() || !bar_.resting() || !level_.resting();

    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void Osd::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Osd::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                      std::uint32_t width, std::uint32_t height) {
    auto& osd = *static_cast<Osd*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    osd.width_ = width ? static_cast<int>(width) : static_cast<int>(osdSurfaceWidth);
    osd.height_ = height ? static_cast<int>(height) : static_cast<int>(osdSurfaceHeight);
    osd.animating_ = true;
    osd.lastFrame_ = std::chrono::steady_clock::now();
    osd.draw();
}

void Osd::onClosed(void* data, zwlr_layer_surface_v1*) { static_cast<Osd*>(data)->gone_ = true; }

void Osd::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& osd = *static_cast<Osd*>(data);
    if (!osd.fractionalScale_) osd.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Osd::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Osd*>(data)->setScale(scale120);
}

void Osd::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& osd = *static_cast<Osd*>(data);
    wl_callback_destroy(callback);
    osd.frame_ = nullptr;
    if (osd.dirty_) osd.draw();
}
