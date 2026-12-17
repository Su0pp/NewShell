#include "lock.hpp"

#include <wayland-egl.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <stdexcept>

#include "app.hpp"
#include "settings.hpp"
#include "system.hpp"

using namespace std::chrono_literals;

// ---- One monitor's surface ----------------------------------------------------

class Lock::Surface : public PointerTarget {
public:
    Surface(Lock& lock, wl_output* output, std::string name) : lock_(lock), output_(output), name_(std::move(name)) {
        App& app = lock_.app_;
        static const wl_surface_listener surfaceListener = {
            .enter = [](void*, wl_surface*, wl_output*) {},
            .leave = [](void*, wl_surface*, wl_output*) {},
            .preferred_buffer_scale = onPreferredBufferScale,
            .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
        };
        static const ext_session_lock_surface_v1_listener lockListener = {.configure = onConfigure};
        static const wp_fractional_scale_v1_listener fractionalListener = {.preferred_scale = onFractionalScale};

        surface_ = wl_compositor_create_surface(app.compositor());
        wl_surface_add_listener(surface_, &surfaceListener, this);
        if (app.viewporter()) {
            viewport_ = wp_viewporter_get_viewport(app.viewporter(), surface_);
            if (app.fractionalScaleManager()) {
                fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(app.fractionalScaleManager(), surface_);
                wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
            }
        }
        lockSurface_ = ext_session_lock_v1_get_lock_surface(lock_.lock_, surface_, output_);
        ext_session_lock_surface_v1_add_listener(lockSurface_, &lockListener, this);
        // No commit yet: the first one carries the buffer, after the configure.
    }

    ~Surface() override {
        if (frame_) wl_callback_destroy(frame_);
        if (eglSurface_ != EGL_NO_SURFACE) lock_.app_.egl().destroySurface(eglSurface_);
        if (window_) wl_egl_window_destroy(window_);
        if (lockSurface_) ext_session_lock_surface_v1_destroy(lockSurface_);
        if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
        if (viewport_) wp_viewport_destroy(viewport_);
        if (surface_) wl_surface_destroy(surface_);
    }

    wl_surface* surface() const { return surface_; }
    wl_output* output() const { return output_; }
    const std::string& name() const { return name_; }
    float shapeWidth() const { return static_cast<float>(width_); }
    bool animating() const { return animating_; }

    void requestRedraw() {
        if (!configured_) return;
        if (frame_) {
            dirty_ = true;
        } else {
            draw();
        }
    }

    bool pointerMoved(float x, float y) override {
        const Control control = scene_.controlAt(x, y);
        if (control == ui_.hovered()) return false;
        ui_.hover(control);
        requestRedraw();
        return true;
    }
    void pointerButton(bool pressed) override {
        if (pressed) {
            ui_.press();
        } else {
            lock_.activate(ui_.release());
        }
        requestRedraw();
    }
    void pointerSecondary() override {}
    void pointerMiddle() override {}
    void pointerScrolled(int) override {}
    void pointerLeft() override {
        ui_.leave();
        requestRedraw();
    }
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    void draw() {
        if (width_ <= 0 || height_ <= 0) return;
        App& app = lock_.app_;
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
            eglSurface_ = app.egl().createSurface(window_);
        } else {
            wl_egl_window_resize(window_, bufferWidth, bufferHeight, 0, 0);
        }
        app.egl().makeCurrent(eglSurface_);

        static const wl_callback_listener frameListener = {.done = onFrame};
        if (frame_) wl_callback_destroy(frame_);
        frame_ = wl_surface_frame(surface_);
        wl_callback_add_listener(frame_, &frameListener, this);
        dirty_ = false;

        const auto now = std::chrono::steady_clock::now();
        float seconds = 0;
        if (animating_) {
            const float elapsed = std::chrono::duration<float>(now - lastFrame_).count();
            seconds = std::min(elapsed, 0.05f) * theme::motionSpeed;
            ui_.advance(seconds);
            present_.step(seconds);
            lock_.stepShake(now);
            if (backdrop_) fade_ = std::min(1.0f, fade_ + seconds / 0.7f);
        }
        lastFrame_ = now;
        if (!backdrop_) {
            if (const std::string path = wallpaperPath(); !path.empty())
                backdrop_ = app.backdrops().get(path, width_, height_);
        }

        // A session button waits 3.5 seconds for its confirming click.
        if (!lock_.armed_.empty() && now - lock_.armedAt_ > 3500ms) lock_.armed_.clear();
        static const char* const buttons[3] = {"logout", "reboot", "poweroff"};
        for (int i = 0; i < 3; ++i) {
            arm_[static_cast<std::size_t>(i)].setTarget(lock_.armed_ == buttons[i] ? 1.0f : 0.0f);
            arm_[static_cast<std::size_t>(i)].step(seconds);
        }
        LockState state = lock_.stateFor(*this);
        for (int i = 0; i < 3; ++i) state.armed[static_cast<std::size_t>(i)] = arm_[static_cast<std::size_t>(i)].value();
        ui_.setPlaying(state.media.available && state.media.playing);
        if (state.lyricsOn) ui_.setLyricIndex(static_cast<float>(state.lyrics.index), state.lyrics.lines->id);
        scene_ = layoutLock(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
        // The wave in the progress line moves while the music plays.
        animating_ = ui_.moving() || !present_.resting() || (backdrop_ && fade_ < 1.0f) ||
                     !lock_.shake_.resting() || (state.media.available && state.media.playing) ||
                     !lock_.armed_.empty() ||
                     !std::ranges::all_of(arm_, [](const Spring& spring) { return spring.resting(); });

        Renderer& renderer = app.renderer();
        renderer.begin(width_, height_, bufferWidth, bufferHeight);
        const Rect full{0, 0, static_cast<float>(width_), static_cast<float>(height_)};
        renderer.roundedRect(full, 0.0f, theme::surface);
        if (backdrop_) renderer.picture(full, 0.0f, *backdrop_, std::min(1.0f, fade_));
        // Keeps the clock and the card readable over any picture.
        renderer.roundedRect(full, 0.0f, theme::Color{theme::surface.r, theme::surface.g, theme::surface.b, 0.45f});
        for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
        for (const Wave& w : scene_.waves)
            renderer.wave(w.x, w.y, w.width, w.amplitude, w.wavelength, w.phase, w.thickness, w.color);
        for (const Picture& picture : scene_.pictures)
            renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
        for (const Label& label : scene_.labels)
            renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
        for (const Layer* layer : {&scene_.status, &scene_.deviceList, &scene_.top}) {
            for (const Shape& shape : layer->shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
            for (const Wave& w : layer->waves)
                renderer.wave(w.x, w.y, w.width, w.amplitude, w.wavelength, w.phase, w.thickness, w.color);
            for (const Picture& picture : layer->pictures)
                renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
            for (const Label& label : layer->labels)
                renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
        }
        app.egl().swap(eglSurface_, {});
        dirty_ = animating_;
    }

    // The wallpaper this monitor shows; asked once.
    std::string wallpaperPath() {
        if (!asked_) {
            asked_ = true;
            path_ = lock_.app_.wallpapers().current(name_);
            if (path_.empty()) path_ = lock_.app_.wallpapers().current("");
        }
        return path_;
    }

    void setScale(std::uint32_t scale120) {
        if (scale120 == 0 || scale120 == scale120_) return;
        scale120_ = scale120;
        requestRedraw();
    }

    static void onConfigure(void* data, ext_session_lock_surface_v1* lockSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height) {
        auto& self = *static_cast<Surface*>(data);
        ext_session_lock_surface_v1_ack_configure(lockSurface, serial);
        self.width_ = static_cast<int>(width);
        self.height_ = static_cast<int>(height);
        self.configured_ = true;
        self.animating_ = true;
        self.lastFrame_ = std::chrono::steady_clock::now();
        self.present_.setTarget(1.0f);
        self.draw();
    }
    static void onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
        auto& self = *static_cast<Surface*>(data);
        if (!self.fractionalScale_) self.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
    }
    static void onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
        static_cast<Surface*>(data)->setScale(scale120);
    }
    static void onFrame(void* data, wl_callback* callback, std::uint32_t) {
        auto& self = *static_cast<Surface*>(data);
        wl_callback_destroy(callback);
        self.frame_ = nullptr;
        if (self.dirty_) self.draw();
    }

    friend class Lock;

    Lock& lock_;
    wl_output* output_;
    std::string name_;
    wl_surface* surface_ = nullptr;
    ext_session_lock_surface_v1* lockSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;

    int width_ = 0;
    int height_ = 0;
    std::uint32_t scale120_ = 120;
    bool configured_ = false;
    bool dirty_ = false;
    bool animating_ = false;
    std::chrono::steady_clock::time_point lastFrame_;

    Interaction ui_;
    Scene scene_;
    Spring present_{theme::springSpatial};
    std::array<Spring, 3> arm_{Spring{theme::springSpatial}, Spring{theme::springSpatial}, Spring{theme::springSpatial}};
    float fade_ = 0;
    bool asked_ = false;
    std::string path_;
    std::shared_ptr<const Image> backdrop_;
};

// ---- The lock -----------------------------------------------------------------

Lock::Lock(App& app) : app_(app), started_(std::chrono::steady_clock::now()) {
    if (!app_.sessionLockManager()) throw std::runtime_error("the compositor does not support ext-session-lock-v1");
    password_.reserve(1100);  // no reallocation, so no stray copies of what was typed
    static const ext_session_lock_v1_listener listener = {.locked = onLocked, .finished = onFinished};
    lock_ = ext_session_lock_manager_v1_lock(app_.sessionLockManager());
    ext_session_lock_v1_add_listener(lock_, &listener, this);
    if (Notifications* notifications = app_.notifications()) {
        for (const Notification& item : notifications->list()) newestSeen_ = std::max(newestSeen_, item.id);
        for (const Notification& item : notifications->history()) newestSeen_ = std::max(newestSeen_, item.id);
    }
    for (const auto& [handle, name] : app_.outputHandles()) addOutput(handle, name);
    shake_.setTarget(0.0f);
}

Lock::~Lock() {
    if (!password_.empty()) explicit_bzero(password_.data(), password_.size());
    surfaces_.clear();
    // Destroying the lock object while locked would be a protocol error, and the session has to
    // stay locked if the shell goes away, so it is simply left.
}

void Lock::onLocked(void* data, ext_session_lock_v1*) {
    auto& lock = *static_cast<Lock*>(data);
    lock.locked_ = true;
    lock.app_.lockReached();
}

void Lock::onFinished(void* data, ext_session_lock_v1*) {
    auto& lock = *static_cast<Lock*>(data);
    if (!lock.locked_) std::fprintf(stderr, "could not lock: another screen locker is running\n");
    lock.done_ = true;
}

void Lock::addOutput(wl_output* output, const std::string& name) {
    if (done_) return;
    for (const auto& surface : surfaces_)
        if (surface->output() == output) return;
    surfaces_.push_back(std::make_unique<Surface>(*this, output, name));
}

void Lock::removeOutput(wl_output* output) {
    std::erase_if(surfaces_, [&](const auto& surface) { return surface->output() == output; });
}

PointerTarget* Lock::targetFor(const wl_surface* surface) const {
    for (const auto& item : surfaces_)
        if (item->surface() == surface) return item.get();
    return nullptr;
}

void Lock::redraw() {
    for (auto& surface : surfaces_) surface->requestRedraw();
}

LockState Lock::stateFor(const Surface&) const {
    LockState state;
    state.present = 1;
    const auto now = std::chrono::steady_clock::now();
    const std::time_t wall = std::time(nullptr);
    std::tm local{};
    localtime_r(&wall, &local);
    char buffer[64];
    std::strftime(buffer, sizeof buffer, "%H", &local);
    state.hours = buffer;
    std::strftime(buffer, sizeof buffer, "%M", &local);
    state.minutes = buffer;
    std::strftime(buffer, sizeof buffer, "%A, %-d %B", &local);
    state.date = buffer;
    state.weather = app_.weatherView();
    state.user = sys::userName();
    const int hour = local.tm_hour;
    const char* greeting = hour >= 5 && hour < 12 ? "Good morning"
                           : hour >= 12 && hour < 18 ? "Good afternoon"
                           : hour >= 18 && hour < 22 ? "Good evening"
                                                     : "Good night";
    state.greeting = std::string(greeting) + ", " + state.user;
    state.phase = std::chrono::duration<float>(now - started_).count();
    for (std::size_t i = 0; i < password_.size(); ++i)
        if ((static_cast<unsigned char>(password_[i]) & 0xc0) != 0x80) ++state.typed;
    state.status = status_;
    state.capsLock = app_.input() && app_.input()->capsLock();
    state.shake = shake_.value();

    if (batteryAt_ == std::chrono::steady_clock::time_point{} || now - batteryAt_ > 30s) {
        battery_ = sys::readBattery();
        batteryAt_ = now;
    }
    state.hasBattery = battery_.available;
    state.battery = battery_.percent;
    state.charging = battery_.charging;
    if (Wifi* wifi = app_.wifi()) {
        const WifiState known = wifi->state();
        if (const WifiState::Network* active = known.active()) state.wifi = active->ssid;
    }
    if (Bluetooth* bluetooth = app_.bluetooth()) {
        for (const BluetoothState::Device& device : bluetooth->state().devices) {
            if (device.connected) {
                state.bluetooth = device.name;
                break;
            }
        }
    }
    if (Media* media = app_.media()) {
        state.media = media->state();
        if (state.media.art.get() != coverOf_) {
            coverOf_ = state.media.art.get();
            tint_ = coverOf_ ? coverTint(*coverOf_) : std::nullopt;
            blurred_ = coverOf_ ? blurredCover(*coverOf_) : nullptr;
        }
        state.blurred = blurred_;
        state.tint = tint_;
        if (Settings::get().lockLyrics()) {
            if (Lyrics* source = app_.lyrics()) {
                state.lyrics = source->list(state.media.kaiku, state.media.position, state.media.playing);
                if (state.lyrics.lines && !state.lyrics.lines->text.empty()) {
                    if (lyricRowsId_ != state.lyrics.lines->id) {
                        const Renderer& measure = app_.renderer();
                        auto rows = std::make_shared<std::vector<std::array<int, 2>>>();
                        for (const std::string& line : state.lyrics.lines->text)
                            rows->push_back({measure.textLines(line, lockLyricStyle(false), lockLyricWidth),
                                             measure.textLines(line, lockLyricStyle(true), lockLyricWidth)});
                        lyricRows_ = std::move(rows);
                        lyricRowsId_ = state.lyrics.lines->id;
                    }
                    state.lyricRows = lyricRows_;
                    state.lyricsOn = true;
                }
            }
        }
    }
    if (Notifications* notifications = app_.notifications()) {
        // Newest first.
        const auto& list = notifications->list();
        const auto wall_now = std::chrono::system_clock::now();
        for (auto it = list.rbegin(); it != list.rend(); ++it) {
            if (it->id <= newestSeen_) continue;
            const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(wall_now - it->time).count();
            std::string ago = seconds < 60 ? "now" : seconds < 3600 ? std::to_string(seconds / 60) + "m"
                              : seconds < 86400 ? std::to_string(seconds / 3600) + "h" : std::to_string(seconds / 86400) + "d";
            state.notes.push_back({it->app, it->summary, it->body, std::move(ago), it->icon});
        }
    }
    state.measure = [this](const std::string& content, const TextStyle& style) {
        return app_.renderer().textWidth(content, style);
    };
    return state;
}

// ---- Typing and checking ------------------------------------------------------

void Lock::typed(const KeyPress& press) {
    if (done_ || status_ == LockState::Status::Checking) return;
    const auto previous = [&](std::size_t at) {
        while (at > 0 && (static_cast<unsigned char>(password_[--at]) & 0xc0) == 0x80) {}
        return at;
    };
    bool changed = false;
    switch (press.kind) {
        case KeyPress::Kind::Text:
            if (password_.size() + press.text.size() <= 1024) {
                password_ += press.text;
                changed = true;
            }
            break;
        case KeyPress::Kind::Backspace:
            if (!password_.empty()) {
                if (press.ctrl) {
                    explicit_bzero(password_.data(), password_.size());
                    password_.clear();
                } else {
                    const std::size_t at = previous(password_.size());
                    explicit_bzero(password_.data() + at, password_.size() - at);
                    password_.resize(at);
                }
                changed = true;
            }
            break;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                std::string pasted = input->clipboardText();
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos) pasted.resize(end);
                if (password_.size() + pasted.size() <= 1024) {
                    password_ += pasted;
                    changed = true;
                }
                if (!pasted.empty()) explicit_bzero(pasted.data(), pasted.size());
            }
            break;
        case KeyPress::Kind::Enter: submit(); return;
        default: break;
    }
    if (changed) {
        status_ = LockState::Status::Idle;  // a new try: the old complaint goes
        redraw();
    }
}

void Lock::clear() {
    if (done_ || status_ == LockState::Status::Checking) return;
    if (!password_.empty()) explicit_bzero(password_.data(), password_.size());
    password_.clear();
    status_ = LockState::Status::Idle;
    redraw();
}

void Lock::submit() {
    if (password_.empty() || !locked_) return;
    if (auth_.submit(password_)) {
        password_.clear();
        status_ = LockState::Status::Checking;
        redraw();
    }
}

void Lock::collectAuth() {
    const std::optional<bool> answer = auth_.collect();
    if (!answer) return;
    if (*answer) {
        unlock();
    } else {
        wrong();
    }
}

void Lock::stepShake(std::chrono::steady_clock::time_point now) {
    const float elapsed = std::chrono::duration<float>(now - shakeAt_).count();
    shakeAt_ = now;
    shake_.step(std::min(elapsed, 0.05f) * theme::motionSpeed);
}

void Lock::wrong() {
    shakeAt_ = std::chrono::steady_clock::now();
    status_ = LockState::Status::Wrong;
    shake_.jump(34.0f);
    shake_.setTarget(0.0f);
    redraw();
}

void Lock::unlock() {
    if (done_) return;
    if (!password_.empty()) explicit_bzero(password_.data(), password_.size());
    password_.clear();
    if (lock_ && locked_) ext_session_lock_v1_unlock_and_destroy(lock_);
    lock_ = nullptr;
    surfaces_.clear();
    done_ = true;
    app_.flushDisplay();
}

void Lock::activate(const Control& control) {
    if (control.kind == ControlKind::LockSubmit) {
        submit();
        return;
    }
    if (control.kind == ControlKind::PowerAction) {
        // Nothing here needs the password, so the first click only arms the button.
        if (armed_ != control.id) {
            armed_ = control.id;
            armedAt_ = std::chrono::steady_clock::now();
            redraw();
            return;
        }
        armed_.clear();
        if (control.id == "logout") sys::logout();
        if (control.id == "reboot") sys::reboot();
        if (control.id == "poweroff") sys::powerOff();
        redraw();
        return;
    }
    Media* media = app_.media();
    if (!media) return;
    switch (control.kind) {
        case ControlKind::Previous: media->previous(); break;
        case ControlKind::Play: media->playPause(); break;
        case ControlKind::Next: media->next(); break;
        default: break;
    }
}
