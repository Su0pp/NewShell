#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <array>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "auth.hpp"
#include "keys.hpp"
#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "system.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The lock screen, on the ext-session-lock protocol: the compositor itself hides everything
// else on every monitor and keeps it hidden until we say the password was right. Each monitor
// gets a surface with the wallpaper, a clock and the password card.
class Lock {
public:
    // Asks the compositor to lock the session. Throws if it cannot.
    explicit Lock(App& app);
    ~Lock();
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;

    // The compositor has hidden everything.
    bool locked() const { return locked_; }
    // Over: the password was right, or the compositor would not lock. Whoever owns the lock
    // deletes it then.
    bool done() const { return done_; }

    PointerTarget* targetFor(const wl_surface* surface) const;
    void addOutput(wl_output* output, const std::string& name);
    void removeOutput(wl_output* output);

    void typed(const KeyPress& press);
    // Escape: empties the field.
    void clear();
    void redraw();
    // The wallpaper pictures are ready, or something else about the screen changed.
    void backdropsChanged() { redraw(); }

    int authFd() const { return auth_.fd(); }
    // Call when authFd() is readable.
    void collectAuth();

private:
    class Surface;
    friend class Surface;

    void unlock();
    void wrong();
    void activate(const Control& control);
    void submit();
    LockState stateFor(const Surface& surface) const;

    static void onLocked(void* data, ext_session_lock_v1* lock);
    static void onFinished(void* data, ext_session_lock_v1* lock);

    App& app_;
    ext_session_lock_v1* lock_ = nullptr;
    std::vector<std::unique_ptr<Surface>> surfaces_;
    Authenticator auth_;
    bool locked_ = false;
    bool done_ = false;

    std::string password_;
    LockState::Status status_ = LockState::Status::Idle;
    Spring shake_{theme::springSpatial};
    // Every output draws the card, so the shake is stepped once per moment, not once per surface.
    void stepShake(std::chrono::steady_clock::time_point now);
    std::chrono::steady_clock::time_point shakeAt_;
    std::string armed_;  // the session button waiting for its confirming click, or empty
    std::chrono::steady_clock::time_point armedAt_;
    std::uint32_t newestSeen_ = 0;  // notifications up to this id arrived before the lock
    std::chrono::steady_clock::time_point started_;

    // Looked up now and then, not for every frame.
    mutable sys::Battery battery_;
    mutable std::chrono::steady_clock::time_point batteryAt_{};
    // The player's cover and what is made from it.
    mutable const Image* coverOf_ = nullptr;
    mutable std::uint64_t lyricRowsId_ = 0;
    mutable std::shared_ptr<const std::vector<std::array<int, 2>>> lyricRows_;
    mutable std::shared_ptr<const Image> blurred_;
    mutable std::optional<CoverTint> tint_;
};
