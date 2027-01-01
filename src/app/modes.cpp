// Night mode by the sun, game mode and caffeine.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <format>
#include <utility>

#include "../settings.hpp"

using namespace std::chrono_literals;

void App::watchModes() {
    loop_.before([this] { updateGameMode(); });
    loop_.part(gameHold_);
    loop_.part<sys::NightMode>(night_, [this](sys::NightMode& night) {
        if (!night.collect()) return;
        redrawSoon();
        nightEnded();
    });
    loop_.wait([this] { return nightWait(); });
    loop_.after([this] { updateNight(); });
}

// NEWSHELL_NOW_OFFSET (seconds) shifts the time the sun is worked out for, for tests.
sun::Clock::time_point App::nightNow() const {
    static const long offset = [] {
        const char* text = std::getenv("NEWSHELL_NOW_OFFSET");
        return text ? std::atol(text) : 0L;
    }();
    return sun::Clock::now() + std::chrono::seconds(offset);
}

void App::toggleNight() {
    const Settings& settings = Settings::get();
    const bool on = !night_.on();
    night_.set(on, settings.nightTemperature());
    if (settings.nightAuto()) {
        // Until the sun changes its mind: the tile is not undone a minute later.
        nightOverride_ = night_.on();
        nightFailures_ = 0;
        nightGaveUp_ = false;
    }
    redrawAll();
}

void App::nightEnded() {
    using namespace std::chrono_literals;
    // hyprsunset ends now and then by itself; while the sun asks for it, it is started again,
    // a little later each time, and given up on when it keeps ending.
    if (!Settings::get().nightAuto()) return;
    const auto now = std::chrono::steady_clock::now();
    if (nightStarted_ != std::chrono::steady_clock::time_point{} && now - nightStarted_ > 5min)
        nightFailures_ = 0;  // it had held on for a good while
    // NEWSHELL_NIGHT_FAST shortens the waits, for tests.
    static const bool fast = std::getenv("NEWSHELL_NIGHT_FAST") != nullptr;
    static constexpr std::chrono::milliseconds backoff[] = {1000ms, 3000ms, 10000ms, 30000ms, 60000ms, 60000ms};
    ++nightFailures_;
    if (nightFailures_ == 1) {
        if (const pid_t other = sys::runningHyprsunset(); other > 0)
            std::fprintf(stderr, "night mode: another hyprsunset is running (pid %d), which may be why: "
                                 "only one can hold the screen\n", static_cast<int>(other));
    }
    if (nightFailures_ > 6) {
        nightGaveUp_ = true;
        std::fprintf(stderr,
                     "night mode: hyprsunset keeps ending, so it is left off until the next sunrise or "
                     "sunset (or the tile is used). Its own words are in the state folder's hyprsunset.log\n");
        return;
    }
    const auto wait = backoff[static_cast<std::size_t>(nightFailures_ - 1)] / (fast ? 20 : 1);
    nightRetryAt_ = now + wait;
    std::fprintf(stderr, "night mode: trying hyprsunset again in %lld s\n",
                 static_cast<long long>(wait.count() / 1000));
}

void App::updateNight() {
    const Settings& settings = Settings::get();
    const NightPlan plan{settings.nightAuto(), settings.nightLatitude(), settings.nightLongitude(),
                         settings.nightTemperature()};
    const bool planChanged = !nightPlanKnown_ || !(plan == nightPlan_);
    const bool wasAutomatic = nightPlanKnown_ && nightPlan_.automatic;
    nightPlan_ = plan;
    nightPlanKnown_ = true;
    if (!plan.automatic) {
        nightNextKnown_ = false;
        nightOverride_.reset();
        // Turning the schedule off ends the tint it had made.
        if (wasAutomatic && night_.on()) {
            night_.set(false);
            redrawAll();
            if (panel_) panel_->requestRedraw();
        }
        return;
    }

    const auto now = nightNow();
    const bool due = nightNextKnown_ && nightNext_ && now >= *nightNext_;
    if (planChanged || !nightNextKnown_ || due) {
        if (due) nightOverride_.reset();  // a new sunrise or sunset: the sun decides again
        nightWanted_ = sun::isNight(now, plan.latitude, plan.longitude);
        nightNext_ = sun::nextChange(now, plan.latitude, plan.longitude);
        nightNextKnown_ = true;
        nightFailures_ = 0;
        nightGaveUp_ = false;
        nightRetryAt_ = {};
    }
    const bool wanted = nightOverride_.value_or(nightWanted_);
    const auto steady = std::chrono::steady_clock::now();
    bool changed = false;
    if (wanted && night_.on() && night_.kelvin() != plan.kelvin) {
        night_.retune(plan.kelvin);
        if (night_.on()) nightStarted_ = steady;
        changed = true;
    }
    if (wanted && !night_.on() && steady >= nightRetryAt_ && !nightGaveUp_) {
        if (night_.set(true, plan.kelvin)) {
            nightStarted_ = steady;
        } else {
            nightEnded();  // could not start it: the same waiting as when it ends
        }
        changed = true;
    } else if (!wanted && night_.on()) {
        night_.set(false);
        changed = true;
    }
    if (changed) {
        redrawAll();
        if (panel_) panel_->requestRedraw();
    }
}

int App::nightWait() const {
    if (!nightPlan_.automatic || !nightNextKnown_) return -1;
    using namespace std::chrono;
    int wait = -1;
    const auto add = [&](int ms) { wait = wait < 0 ? ms : std::min(wait, ms); };
    if (nightNext_) {
        const auto left = ceil<milliseconds>(*nightNext_ - nightNow());
        add(std::clamp(static_cast<int>(left.count()), 0, 3600 * 1000));
    }
    const bool wanted = nightOverride_.value_or(nightWanted_);
    if (wanted && !night_.on() && !nightGaveUp_) {
        const auto left = ceil<milliseconds>(nightRetryAt_ - steady_clock::now());
        add(std::max(0, static_cast<int>(left.count())));
    }
    return wait;
}

// Game mode follows a fullscreen window, or the hand. What it changes is read elsewhere (the wallpaper
// players, the visualizer); the springs are told here, and the memory the popups used is given back at once.
void App::updateGameMode() {
    const bool fullscreen = wm_ && wm_->focusedFullscreen() && !lock_;
    gameHold_.collect();
    if (!fullscreen && !gameHold_.active()) gameSuppressed_ = false;
    const bool automatic = ((Settings::get().gameModeAuto() && fullscreen) || gameHold_.active()) && !gameSuppressed_;
    const bool on = gameManual_ || automatic;
    if (on == gameOn_) return;
    gameOn_ = on;
    if (Notifications* notes = notifications()) {
        if (on && Settings::get().gameModeNotifications()) {
            notes->hold(true);
        } else if (!on) {
            const int held = notes->endHold();
            heldShown_ = held > 0;
            if (held > 0) {
                OsdEvent event{};
                event.kind = OsdEvent::Kind::Card;
                event.glyph = theme::glyphBell;
                event.title = "While you were playing";
                event.subtitle = held == 1 ? "1 notification" : std::format("{} notifications", held);
                event.on = true;
                showOsd(event);
            }
        }
    }
    std::fprintf(stderr, "game mode %s%s\n", on ? "on" : "off", on ? (gameManual_ ? " (by hand)" : gameHold_.active() ? " (a game asked for it)" : " (fullscreen window)") : "");
    Spring::setInstant(on);
    if (on) trimAt_ = std::chrono::steady_clock::now();
    redrawAll();
}

void App::toggleGameMode(bool announce) {
    if (gameOn_) {
        // Off, also when a fullscreen window or a game started it: it stays off until that is gone.
        gameManual_ = false;
        gameSuppressed_ = (wm_ && wm_->focusedFullscreen()) || gameHold_.active();
    } else {
        gameManual_ = true;
    }
    heldShown_ = false;
    updateGameMode();
    // The count of held notifications says enough that game mode is off.
    if (!announce || heldShown_) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = theme::glyphGamepad;
    event.title = "Game mode";
    event.subtitle = gameOn_ ? "On" : "Off";
    event.on = gameOn_;
    showOsd(event);
}

void App::toggleCaffeine(bool announce) {
    const bool want = !caffeine();
    const bool done = logind_ && logind_->setAwake(want);
    std::fprintf(stderr, "caffeine %s\n", done ? (want ? "on" : "off") : "unavailable");
    redrawAll();
    if (!announce) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = theme::glyphCoffee;
    event.title = "Caffeine";
    event.subtitle = !done ? "Not available" : caffeine() ? "On" : "Off";
    event.on = caffeine();
    showOsd(event);
}
