#include "toast.hpp"

#include <wayland-egl.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

#include "app.hpp"
#include "input.hpp"

namespace {

// Toasts start below the bar and its margin, like the panel.
constexpr int edgeOffset = theme::barHeight + 2 * theme::barMargin - 4;

}  // namespace

Toasts::Toasts(App& app, wl_output* output, std::string outputName)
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
        app_.layerShell(), surface_, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-toast");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    const bool bottom = app_.atBottom();
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(layerSurface_, static_cast<std::uint32_t>(hubSurfaceWidth), 0);
    zwlr_layer_surface_v1_set_margin(layerSurface_, bottom ? 0 : edgeOffset, 0,
                                     bottom ? edgeOffset : 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    // Toasts never take the keyboard.
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    wl_surface_commit(surface_);
}

Toasts::~Toasts() {
    if (Notifications* notifications = app_.notifications()) notifications->holdToasts(false);
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Toasts::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Toasts::hideAll() {
    hidden_ = true;
    if (Notifications* notifications = app_.notifications()) notifications->holdToasts(false);
    requestRedraw();
}

bool Toasts::finished() const { return gone_ || (drawn_ && cards_.empty()); }

// Brings the cards in line with the notification service: new toasts come in,
// the ones it no longer shows start leaving, and the ones that changed (an app
// replaced its text) are redrawn.
void Toasts::sync() {
    Notifications* notifications = app_.notifications();
    // Toasts of one app fold into its newest (a critical one always has a card of its own): the
    // newest says how many others there are.
    std::vector<std::uint32_t> ids;
    std::map<std::uint32_t, int> more;
    if (notifications && !hidden_) {
        std::map<std::string, std::uint32_t> newest;
        for (const std::uint32_t id : notifications->toasts()) {
            const Notification* note = notifications->find(id);
            if (!note) continue;
            if (note->urgency < 2) {
                if (const auto seen = newest.find(note->app); seen != newest.end()) {
                    ++more[seen->second];
                    continue;
                }
                newest[note->app] = id;
            }
            ids.push_back(id);
        }
    }
    const bool changed = notifications && notifications->revision() != revision_;
    if (notifications) revision_ = notifications->revision();

    for (Card& card : cards_) {
        const bool wanted = std::ranges::find(ids, card.note.id) != ids.end();
        if (!wanted && !card.leaving) {
            card.leaving = true;
            card.present.setTarget(0.0f);
        }
        if (wanted && card.leaving) {  // it came back, as a replaced notification does
            card.leaving = false;
            card.present.setTarget(1.0f);
        }
    }
    // Newest first, so that is the order the stack has.
    std::vector<Card> next;
    for (const std::uint32_t id : ids) {
        const Notification* note = notifications->find(id);
        if (!note) continue;
        auto existing = std::ranges::find_if(cards_, [&](const Card& c) { return c.note.id == id; });
        if (existing == cards_.end()) {
            Card card;
            card.note = viewOf(*note, app_.renderer());
            card.present.jump(0.0f);
            card.present.setTarget(1.0f);
            next.push_back(std::move(card));
        } else {
            if (changed) existing->note = viewOf(*note, app_.renderer());
            next.push_back(std::move(*existing));
            cards_.erase(existing);
        }
    }
    for (Card& card : next) {
        const auto count = more.find(card.note.id);
        card.note.more = count == more.end() ? 0 : count->second;
    }
    // What is left was not in the list: those cards shrink away, below the rest.
    for (Card& card : cards_) next.push_back(std::move(card));
    cards_ = std::move(next);
}

void Toasts::draw() {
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
        for (Card& card : cards_) card.present.step(seconds);
    }
    lastFrame_ = now;
    sync();
    // Cards that have shrunk away are forgotten.
    std::erase_if(cards_, [](const Card& card) {
        return card.leaving && card.present.value() <= 0.01f && card.present.resting();
    });

    ToastState state;
    state.atBottom = app_.atBottom();
    for (const Card& card : cards_) state.cards.push_back({card.note, card.present.value()});
    scene_ = layoutToasts(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    setInputRegion();
    // Cards come and go under a pointer that stays where it is: what it is over
    // now decides the hover, and whether toasts are held.
    if (pointer_) {
        const Control under = scene_.controlAt(pointer_->x, pointer_->y);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
        if (Notifications* notifications = app_.notifications())
            notifications->holdToasts(under.kind != ControlKind::None);
    }
    animating_ = ui_.moving() || std::ranges::any_of(cards_, [](const Card& card) {
                     return !card.present.resting();
                 });

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void Toasts::setInputRegion() {
    wl_region* region = wl_compositor_create_region(app_.compositor());
    // Only the cards: everything else on the surface lets clicks through.
    for (const Rect& card : scene_.pills) {
        wl_region_add(region, static_cast<int>(std::floor(card.x)), static_cast<int>(std::floor(card.y)),
                      static_cast<int>(std::ceil(card.width)) + 1,
                      static_cast<int>(std::ceil(card.height)) + 1);
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

bool Toasts::pointerMoved(float x, float y) {
    pointer_ = Point{x, y};
    const Control control = scene_.controlAt(x, y);
    // While the pointer is on a toast none of them goes.
    if (Notifications* notifications = app_.notifications())
        notifications->holdToasts(control.kind != ControlKind::None);
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    requestRedraw();
    return true;
}

void Toasts::pointerButton(bool pressed) {
    if (pressed) {
        ui_.press();
    } else {
        const Control clicked = ui_.release();
        activate(clicked);
    }
    requestRedraw();
}

void Toasts::pointerSecondary() {
    const Control& over = ui_.hovered();
    if (over.kind == ControlKind::NotificationCard || over.kind == ControlKind::NotificationAction ||
        over.kind == ControlKind::NotificationDismiss || over.kind == ControlKind::NotificationMute) {
        if (over.kind == ControlKind::NotificationMute) return;
        activate({ControlKind::NotificationDismiss, over.id.substr(0, over.id.find(':'))});
    }
}

void Toasts::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    if (Notifications* notifications = app_.notifications()) notifications->holdToasts(false);
    requestRedraw();
}

void Toasts::activate(const Control& clicked) {
    Notifications* notifications = app_.notifications();
    if (!notifications) return;
    if (clicked.kind == ControlKind::NotificationMute) {
        // Silences the app and takes its toasts away.
        notifications->setMuted(clicked.id, true);
        for (const std::uint32_t shown : notifications->toasts()) {
            const Notification* note = notifications->find(shown);
            if (note && note->app == clicked.id) notifications->hideToast(shown);
        }
        app_.notificationsChanged();
        return;
    }
    const std::string number = clicked.id.substr(0, clicked.id.find(':'));
    std::uint32_t id = 0;
    try {
        id = static_cast<std::uint32_t>(std::stoul(number));
    } catch (...) {
        return;
    }
    switch (clicked.kind) {
        case ControlKind::NotificationCard: {
            const Notification* note = notifications->find(id);
            // A click goes to the app if it asked for that, else just clears the toast.
            if (note && note->hasDefault()) {
                notifications->invoke(id, "default");
            } else {
                notifications->hideToast(id);
            }
            break;
        }
        case ControlKind::NotificationDismiss: notifications->dismiss(id); break;
        case ControlKind::NotificationAction: {
            const std::size_t colon = clicked.id.find(':');
            if (colon != std::string::npos) notifications->invoke(id, clicked.id.substr(colon + 1));
            break;
        }
        default: return;
    }
    app_.notificationsChanged();
}

void Toasts::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Toasts::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                         std::uint32_t width, std::uint32_t height) {
    auto& toasts = *static_cast<Toasts*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    toasts.width_ = width ? static_cast<int>(width) : static_cast<int>(hubSurfaceWidth);
    toasts.height_ = height ? static_cast<int>(height) : 600;
    toasts.animating_ = true;
    toasts.lastFrame_ = std::chrono::steady_clock::now();
    toasts.draw();
}

void Toasts::onClosed(void* data, zwlr_layer_surface_v1*) {
    auto& toasts = *static_cast<Toasts*>(data);
    toasts.gone_ = true;
}

void Toasts::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& toasts = *static_cast<Toasts*>(data);
    if (!toasts.fractionalScale_)
        toasts.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Toasts::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Toasts*>(data)->setScale(scale120);
}

void Toasts::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& toasts = *static_cast<Toasts*>(data);
    wl_callback_destroy(callback);
    toasts.frame_ = nullptr;
    if (toasts.dirty_) toasts.draw();
}
