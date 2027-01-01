// The player, its lyrics and the visualizer.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <utility>

#include "../settings.hpp"

using namespace std::chrono_literals;

namespace {

// How often a moving progress bar is redrawn, and how often the position is
// checked, since not every player announces jumps.
constexpr auto tickInterval = 250ms;
constexpr auto wordTick = 80ms;  // while sung words light up
constexpr auto syncInterval = 5s;

}  // namespace

void App::watchMusic() {
    loop_.before([this] {
        if (media_ && media_->process()) redrawSoon();
        if (lyrics_ && media_) {
            const Media::KaikuPlayers kaiku = media_->kaiku();
            kaikuShown_ = kaiku.shown;
            if (lyrics_->setRunning(kaiku.running)) redrawSoon();
            if (lyrics_->process()) redrawSoon();
        }
        if (media_ && media_->songChanged()) showSong();
        // The visualizer listens only while the shown player plays.
        cava_.listen(media_ && media_->playing() && !gameOn_);
        cava_.update();
    });
    loop_.service(media_);
    for (const int which : {0, 1}) loop_.watch([this, which] { return Loop::Watch{lyrics_ ? lyrics_->fd(which) : -1}; });
    loop_.wait([this] { return lyrics_ ? lyrics_->timeout() : -1; });
    loop_.part<Cava>(cava_, [this](Cava& cava) { levelsCame_ |= cava.read(); });
    loop_.wait([this] { return song_ ? song_->timeout() : -1; });
    loop_.wait([this] {
        int wait = -1;  // hand-scrolled lyrics gliding back
        for (const auto& output : outputs_)
            if (output->bar) wait = sooner(wait, output->bar->glideWait());
        return wait;
    });
    loop_.wait([this] {
        if (!progressMoving()) {
            nextTick_.reset();
            return -1;
        }
        if (!nextTick_) nextTick_ = std::chrono::steady_clock::now() + currentTick();
        return millisecondsUntil(*nextTick_);
    });
    loop_.after([this] {
        const bool levels = std::exchange(levelsCame_, false);
        for (auto& output : outputs_) {
            if (!output->bar) continue;
            if (levels) output->bar->levelsChanged();
            output->bar->glideTick();
        }
        if (nextTick_ && std::chrono::steady_clock::now() >= *nextTick_) tickProgress();
        if (song_) song_->tick();
        if (song_ && song_->finished()) song_.reset();
    });
}

bool App::progressMoving() const {
    return media_ && media_->playing() &&
           ((panel_ && panel_->showsProgress()) ||
            std::ranges::any_of(outputs_, [](const auto& output) {
                return output->bar && output->bar->showsProgress();
            }));
}

// Lit words need more frequent redraws than a progress bar does.
std::chrono::milliseconds App::currentTick() const {
    const bool card = panel_ && panel_->isOpen() && lyrics_ && lyrics_->wordTimed(kaikuShown_);
    const bool popup = std::ranges::any_of(
        outputs_, [](const auto& output) { return output->bar && output->bar->showsWords(); });
    return card || popup ? wordTick : tickInterval;
}

void App::tickProgress() {
    nextTick_.reset();
    const auto now = std::chrono::steady_clock::now();
    if (now - lastSync_ >= syncInterval) {
        lastSync_ = now;
        media_->syncPosition();
    }
    for (auto& output : outputs_) {
        if (output->bar && output->bar->showsProgress()) output->bar->requestRedraw();
    }
    if (panel_ && panel_->showsProgress()) panel_->requestRedraw();
}

void App::showSong() {
    static const bool off = std::getenv("NEWSHELL_NO_SONG_CARD") != nullptr;
    if (!Settings::get().songCard() || off) return;
    // Not over the control centre or a popup, which already show the song.
    if (panel_ || switcher_ || launcher_ || overview_ || capture_ || scroll_ || backdropCapture_ || lock_) return;
    for (const auto& output : outputs_) {
        if (output->bar && output->bar->popupOpen()) return;
    }
    if (song_ && !song_->finished()) {
        song_->restart();
        return;
    }
    Output* chosen = focusedOutput();
    if (chosen) song_ = std::make_unique<SongCard>(*this, chosen->handle, chosen->name);
}
