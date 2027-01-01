#include "songcard.hpp"

#include <algorithm>
#include <cmath>

#include "app.hpp"
#include "input.hpp"
#include "media.hpp"

namespace {

// Like the toasts: below the bar and its margin.
constexpr int edgeOffset = theme::barHeight + 2 * theme::barMargin - 4;
constexpr auto shownFor = std::chrono::milliseconds(3000);

}  // namespace

SongCard::SongCard(App& app, wl_output* output, std::string outputName)
    : ShellWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-song"), outputName_(std::move(outputName)) {
    width_ = static_cast<int>(songCardWidth + 2 * songSurfaceMargin);
    height_ = static_cast<int>(songCardHeight + 2 * songSurfaceMargin);
    const bool bottom = app_.atBottom();
    // Anchored to one edge only, so the compositor centres it along that edge.
    place(bottom ? edgeBottom : edgeTop, static_cast<float>(width_), static_cast<float>(height_));
    zwlr_layer_surface_v1_set_margin(layer_, bottom ? 0 : edgeOffset, 0, bottom ? edgeOffset : 0, 0);
    map();
    until_ = std::chrono::steady_clock::now() + shownFor;
    present_.jump(0.0f);
    present_.setTarget(1.0f);
}

void SongCard::restart() {
    until_ = std::chrono::steady_clock::now() + shownFor;
    if (leaving_) {
        leaving_ = false;
        present_.setTarget(1.0f);
    }
    pending_ = true;
}

void SongCard::hide() {
    if (leaving_) return;
    leaving_ = true;
    present_.setTarget(0.0f);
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

void SongCard::resized(int width, int height) {
    // Its time starts when it can be seen.
    until_ = std::chrono::steady_clock::now() + shownFor;
    configured(width, height);
}

Scene SongCard::layout(Renderer&) {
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
    return layoutSong(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
}

void SongCard::laidOut() { setInput(!leaving_ || present_.value() > 0.3f ? scene_.pills : std::vector<Rect>{}); }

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
    // It stays a moment more after the pointer goes.
    until_ = std::max(until_, std::chrono::steady_clock::now() + std::chrono::milliseconds(1500));
    LayerWindow::pointerLeft();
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

