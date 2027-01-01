// The colours and wallpapers, and how the login screen gets them.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <filesystem>
#include <utility>

#include "../animated.hpp"
#include "../settings.hpp"

void App::watchLook() {
    loop_.service<Wallpapers>(wallpapers_, [this](Wallpapers& wallpapers) {
        if (wallpapers.collect() && switcher_) switcher_->thumbnailsChanged();
    });
    loop_.wait([this] { return fading_ ? 16 : -1; });
    loop_.after([this] {
        checkWallpaperPlayers();
        if (palette::Seed seed; wallpapers_->takeSeed(seed)) {
            themeSeed_ = seed;
            haveThemeSeed_ = true;
            themeDirty_ = true;
        }
        syncTheme();
        shareLook();
    });
}

void App::syncTheme(bool instant) {
    const Settings& settings = Settings::get();
    if (themeDirty_ || settings.revision() != themeRevision_) {
        themeDirty_ = false;
        themeRevision_ = settings.revision();
        const bool fromWallpaper = settings.themeFromWallpaper() && haveThemeSeed_;
        const float scale = static_cast<float>(settings.themeColourfulness());
        ThemeKey key;
        if (fromWallpaper) key = {1, themeSeed_.hue, themeSeed_.chroma, scale, themeSeed_.chromatic};
        else key.mode = 0;
        if (!(key == themeKey_)) {
            themeKey_ = key;
            fadeTo_ = fromWallpaper ? palette::schemeFor(themeSeed_, scale) : theme::tokyoNight();
            if (instant || !ready_) {
                theme::apply(fadeTo_);
                fading_ = false;
            } else {
                fadeFrom_ = theme::current();
                fadeStart_ = std::chrono::steady_clock::now();
                fading_ = true;
            }
        }
    }
    if (!fading_) return;
    constexpr float fadeSeconds = 0.45f;
    const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - fadeStart_).count() / fadeSeconds;
    if (t >= 1.0f) {
        theme::apply(fadeTo_);  // exactly, so that Tokyo Night comes back to the last bit
        fading_ = false;
    } else {
        const float eased = t * t * (3.0f - 2.0f * t);
        theme::apply(palette::blend(fadeFrom_, fadeTo_, eased));
    }
    redrawEverything();
}

// Video and GIF wallpapers stand still while the screen is locked, and on battery when that is wanted;
// a player that cannot be started or has stopped is told in a card.
void App::checkWallpaperPlayers() {
    if (!wallpapers_) return;
    bool pause = lock_ != nullptr || gameOn_;
    if (!pause && power_ && Settings::get().wallpaperPauseBattery()) {
        const PowerState& state = power_->state();
        pause = state.available && state.status == PowerState::Status::Discharging;
    }
    wallpapers_->setPaused(pause);
    const std::string problem = wallpapers_->takeProblem();
    if (problem.empty()) return;
    OsdEvent event{};
    event.kind = OsdEvent::Kind::Card;
    event.glyph = "\U000F02E9";
    event.title = "Wallpaper";
    event.subtitle = problem;
    event.on = false;
    showOsd(event);
}

greeter::Look App::lookNow() const {
    greeter::Look look;
    const theme::Scheme scheme = theme::current();
    look.colours.resize(sizeof scheme / sizeof(float));
    std::memcpy(look.colours.data(), &scheme, sizeof scheme);
    if (!wallpapers_) return look;
    std::vector<std::string> monitors = outputNames();
    monitors.emplace_back();
    for (const std::string& name : monitors) {
        const std::string path = wallpapers_->current(name);
        if (path.empty()) continue;
        // Of a video or a GIF the still picture.
        std::error_code error;
        const std::string poster = Animated::kindByName(path) == Animated::Kind::None ? "" : Animated::posterFile(path);
        look.wallpapers[name] = !poster.empty() && std::filesystem::is_regular_file(poster, error) ? poster : path;
    }
    return look;
}

// Hands the colours and the wallpapers to the login screen, when there is one.
void App::shareLook() {
    if (fading_ || !wallpapers_) return;
    const theme::Scheme scheme = theme::current();
    const std::string colours(reinterpret_cast<const char*>(&scheme), sizeof scheme);
    if (lookFor_ == wallpapers_->revision() && lookTheme_ == colours) return;
    lookFor_ = wallpapers_->revision();
    lookTheme_ = colours;
    if (!greeter::wantsLook()) return;
    greeter::Look look = lookNow();
    // Copying a big picture takes a moment.
    if (look_.joinable()) look_.join();
    look_ = std::thread([look = std::move(look)] { greeter::writeLook(look); });
}
