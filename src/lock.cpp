#include "lock.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "app.hpp"
#include "settings.hpp"
#include "system.hpp"
#include "window.hpp"

using namespace std::chrono_literals;

// ---- One monitor's surface ----------------------------------------------------

class Lock::Surface : public Window {
public:
    Surface(Lock& lock, wl_output* output, std::string name)
        : Window(lock.app_), app_(lock.app_), lock_(lock), output_(output), name_(std::move(name)) {
        static const ext_session_lock_surface_v1_listener listener = {
            .configure =
                [](void* data, ext_session_lock_surface_v1* lockSurface, std::uint32_t serial, std::uint32_t width, std::uint32_t height) {
                    ext_session_lock_surface_v1_ack_configure(lockSurface, serial);
                    static_cast<Surface*>(data)->configured(static_cast<int>(width), static_cast<int>(height));
                },
        };
        present_.setTarget(1.0f);
        lockSurface_ = ext_session_lock_v1_get_lock_surface(lock_.lock_, surface_, output_);
        ext_session_lock_surface_v1_add_listener(lockSurface_, &listener, this);
        // No commit yet: the first one carries the buffer, after the configure.
    }

    ~Surface() override {
        release();
        if (lockSurface_) ext_session_lock_surface_v1_destroy(lockSurface_);
    }

    wl_output* output() const { return output_; }

    void pointerButton(bool pressed) override {
        if (pressed) {
            ui_.press();
        } else {
            lock_.activate(ui_.release());
        }
        requestRedraw();
    }

private:
    void advance(float seconds) override {
        present_.step(seconds);
        for (Spring& button : arm_) button.step(seconds);
        if (seconds > 0) lock_.stepShake(std::chrono::steady_clock::now());
        if (backdrop_) fade_ = std::min(1.0f, fade_ + seconds / 0.7f);
    }

    Scene layout(Renderer&) override {
        if (!backdrop_) {
            if (const std::string path = wallpaperPath(); !path.empty())
                backdrop_ = app_.backdrops().get(path, width_, height_);
        }
        // A session button waits 3.5 seconds for its confirming click.
        if (!lock_.armed_.empty() && std::chrono::steady_clock::now() - lock_.armedAt_ > 3500ms) lock_.armed_.clear();
        static const char* const buttons[3] = {"logout", "reboot", "poweroff"};
        for (std::size_t i = 0; i < 3; ++i) arm_[i].setTarget(lock_.armed_ == buttons[i] ? 1.0f : 0.0f);
        LockState state = lock_.stateFor(*this);
        for (std::size_t i = 0; i < 3; ++i) state.armed[i] = arm_[i].value();
        playing_ = state.media.available && state.media.playing;
        ui_.setPlaying(playing_);
        if (state.lyricsOn) ui_.setLyricIndex(static_cast<float>(state.lyrics.index), state.lyrics.lines->id);
        return layoutLock(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    }

    bool moving() const override {
        // The wave in the progress line moves while the music plays.
        return playing_ || !present_.resting() || (backdrop_ && fade_ < 1.0f) || !lock_.shake_.resting() || !lock_.armed_.empty() ||
               !std::ranges::all_of(arm_, [](const Spring& spring) { return spring.resting(); });
    }

    void underlay(Renderer& renderer) override {
        const Rect full{0, 0, static_cast<float>(width_), static_cast<float>(height_)};
        renderer.roundedRect(full, 0.0f, theme::surface);
        if (backdrop_) renderer.picture(full, 0.0f, *backdrop_, std::min(1.0f, fade_));
        // Keeps the clock and the card readable over any picture.
        renderer.roundedRect(full, 0.0f, theme::Color{theme::surface.r, theme::surface.g, theme::surface.b, 0.45f});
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

    App& app_;
    Lock& lock_;
    wl_output* output_;
    std::string name_;
    ext_session_lock_surface_v1* lockSurface_ = nullptr;

    Spring present_{theme::springSpatial};
    std::array<Spring, 3> arm_{Spring{theme::springSpatial}, Spring{theme::springSpatial}, Spring{theme::springSpatial}};
    bool playing_ = false;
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
                        lyricRows_ = measureLyrics(app_.renderer(), *state.lyrics.lines, lockLyricWidth, true, Settings::get().lyricsRoman());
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
