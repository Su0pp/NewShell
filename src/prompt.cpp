#include "prompt.hpp"

#include <algorithm>
#include <cstring>
#include <stdexcept>

#include "app.hpp"

Prompt::Prompt(App& app, wl_output* output, std::string outputName) : app_(app), outputName_(std::move(outputName)) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        .preferred_buffer_scale = onPreferredBufferScale,
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const zwlr_layer_surface_v1_listener layerListener = {.configure = onConfigure, .closed = onClosed};
    static const wp_fractional_scale_v1_listener fractionalListener = {.preferred_scale = onFractionalScale};
    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ =
                wp_fractional_scale_manager_v1_get_fractional_scale(app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }
    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(app_.layerShell(), surface_, output,
                                                          ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-prompt");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(layerSurface_, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_,
                                                     ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    present_.setTarget(1.0f);
    changed();
    wl_surface_commit(surface_);
}

Prompt::~Prompt() {
    wipe();
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Prompt::wipe() {
    if (!answer_.empty()) explicit_bzero(answer_.data(), answer_.size());
    answer_.clear();
}

void Prompt::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Prompt::close() {
    if (!open_) return;
    open_ = false;
    wipe();
    present_.setTarget(0.0f);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_,
                                                     ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    // Clicks go to the windows again while it fades.
    wl_region* none = wl_compositor_create_region(app_.compositor());
    wl_surface_set_input_region(surface_, none);
    wl_region_destroy(none);
    requestRedraw();
}

void Prompt::reopen() {
    if (open_) return;
    open_ = true;
    present_.setTarget(1.0f);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_,
                                                     ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    wl_surface_set_input_region(surface_, nullptr);
    changed();
}

void Prompt::changed() {
    const Polkit::Request* request = app_.polkit() ? app_.polkit()->current() : nullptr;
    if (!request) return;
    if (request->cookie != cookie_) {
        cookie_ = request->cookie;
        failures_ = request->failures;
        revealed_ = false;
        wipe();
    } else if (request->failures != failures_) {
        failures_ = request->failures;
        shake_.jump(34.0f);
        shake_.setTarget(0.0f);
        lastFrame_ = std::chrono::steady_clock::now();
        animating_ = true;
    }
    requestRedraw();
}

void Prompt::dismiss() {
    if (open_ && app_.polkit()) app_.polkit()->cancel();
}

void Prompt::submit() {
    Polkit* polkit = app_.polkit();
    const Polkit::Request* request = polkit ? polkit->current() : nullptr;
    if (!request) return;
    if (request->state == Polkit::Request::State::Stopped) {
        polkit->retry();
    } else if (request->state == Polkit::Request::State::Asking && !answer_.empty()) {
        polkit->respond(answer_);
    }
    requestRedraw();
}

void Prompt::typed(const KeyPress& press) {
    if (!open_) return;
    const Polkit::Request* request = app_.polkit() ? app_.polkit()->current() : nullptr;
    if (!request || request->state == Polkit::Request::State::Checking) return;
    switch (press.kind) {
        case KeyPress::Kind::Text:
            if (answer_.size() + press.text.size() <= 512) answer_ += press.text;
            break;
        case KeyPress::Kind::Backspace:
            if (answer_.empty()) break;
            if (press.ctrl) {
                wipe();
            } else {
                std::size_t at = answer_.size();
                while (at > 0 && (static_cast<unsigned char>(answer_[--at]) & 0xc0) == 0x80) {}
                explicit_bzero(answer_.data() + at, answer_.size() - at);
                answer_.resize(at);
            }
            break;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                std::string pasted = input->clipboardText();
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos) pasted.resize(end);
                if (answer_.size() + pasted.size() <= 512) answer_ += pasted;
                if (!pasted.empty()) explicit_bzero(pasted.data(), pasted.size());
            }
            break;
        case KeyPress::Kind::Enter: submit(); return;
        default: return;
    }
    requestRedraw();
}

bool Prompt::pointerMoved(float x, float y) {
    pointer_ = {x, y};
    const Control control = scene_.controlAt(x, y);
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    requestRedraw();
    return true;
}

void Prompt::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    requestRedraw();
}

void Prompt::pointerButton(bool pressed) {
    if (!open_) return;
    if (pressed) {
        ui_.press();
    } else {
        switch (ui_.release().kind) {
            case ControlKind::PromptCancel: dismiss(); return;
            case ControlKind::PromptAccept: submit(); return;
            case ControlKind::PromptReveal: revealed_ = !revealed_; break;
            case ControlKind::PromptUser:
                wipe();
                if (app_.polkit()) app_.polkit()->nextUser();
                break;
            default: break;
        }
    }
    requestRedraw();
}

void Prompt::draw() {
    if (width_ <= 0 || height_ <= 0) return;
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

    const auto now = std::chrono::steady_clock::now();
    if (animating_) {
        const float seconds =
            std::min(std::chrono::duration<float>(now - lastFrame_).count(), 0.05f) * theme::motionSpeed;
        ui_.advance(seconds);
        present_.step(seconds);
        shake_.step(seconds);
    }
    lastFrame_ = now;

    Renderer& renderer = app_.renderer();
    const Polkit::Request* request = open_ && app_.polkit() ? app_.polkit()->current() : nullptr;
    if (request) {
        shown_ = {};
        shown_.message = request->message;
        shown_.command = request->command;
        shown_.action = request->action;
        shown_.user = request->users[request->user].name;
        shown_.canSwitch = request->users.size() > 1;
        if (!request->icon.empty()) shown_.icon = app_.icons().named(request->icon);
        shown_.checking = request->state == Polkit::Request::State::Checking;
        shown_.stopped = request->state == Polkit::Request::State::Stopped;
        shown_.error = request->error;
        shown_.info = request->info;
        std::string prompt = request->prompt;
        while (!prompt.empty() && (prompt.back() == ' ' || prompt.back() == ':')) prompt.pop_back();
        shown_.prompt = prompt.empty() ? "Password" : prompt;
        shown_.typed = static_cast<int>(
            std::ranges::count_if(answer_, [](unsigned char c) { return (c & 0xc0) != 0x80; }));
        shown_.canReveal = !request->visible;
        if (revealed_ || request->visible) shown_.text = answer_;
        shown_.revealed = revealed_;
        shown_.capsLock = app_.input() && app_.input()->capsLock();
        shown_.messageLines = renderer.textLines(shown_.message, promptMessageStyle(), promptTextWidth);
        if (!shown_.command.empty())
            shown_.commandLines = renderer.textLines(shown_.command, promptCommandStyle(), promptTextWidth - 24);
    }
    shown_.present = present_.value();
    shown_.shake = shake_.value();
    scene_ = layoutPrompt(static_cast<float>(width_), static_cast<float>(height_), shown_, ui_);
    if (!shown_.text.empty()) explicit_bzero(shown_.text.data(), shown_.text.size());
    shown_.text.clear();
    if (pointer_) {
        const Control under = scene_.controlAt(pointer_->first, pointer_->second);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    animating_ = ui_.moving() || !present_.resting() || !shake_.resting();

    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
    dirty_ = animating_;
}

void Prompt::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Prompt::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial, std::uint32_t width,
                         std::uint32_t height) {
    auto& prompt = *static_cast<Prompt*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    prompt.width_ = static_cast<int>(width);
    prompt.height_ = static_cast<int>(height);
    prompt.animating_ = true;
    prompt.lastFrame_ = std::chrono::steady_clock::now();
    prompt.draw();
}

void Prompt::onClosed(void* data, zwlr_layer_surface_v1*) { static_cast<Prompt*>(data)->gone_ = true; }

void Prompt::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& prompt = *static_cast<Prompt*>(data);
    if (!prompt.fractionalScale_) prompt.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Prompt::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Prompt*>(data)->setScale(scale120);
}

void Prompt::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& prompt = *static_cast<Prompt*>(data);
    wl_callback_destroy(callback);
    prompt.frame_ = nullptr;
    if (prompt.dirty_) prompt.draw();
}
