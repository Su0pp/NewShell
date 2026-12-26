#include "scroll.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <utility>

#include "app.hpp"

using namespace std::chrono_literals;

namespace {

constexpr float barWidthFull = 520, barHeight = 56, barGap = 14;
constexpr auto frameGap = 45ms, idleGap = 110ms;

std::uint32_t milliseconds() {
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    return static_cast<std::uint32_t>(now.tv_sec * 1000 + now.tv_nsec / 1000000);
}

}  // namespace

ScrollCapture::ScrollCapture(App& app, wl_output* output, std::string outputName, const Request& request, const Image& frozen,
                             Grab grab, zwlr_virtual_pointer_manager_v1* pointers)
    // The namespace of the screenshot overlay, so that a layer rule for one is a rule for both.
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "capture"), outputName_(std::move(outputName)), request_(request),
      grab_(std::move(grab)), pointers_(pointers), output_(output) {
    const int frozenHeight = frozen.height ? frozen.height : frozen.size;
    frameWidth_ = frozen.size;
    scale_ = request.surfaceWidth > 0 ? static_cast<float>(frozen.size) / request.surfaceWidth : 1.0f;
    const auto pixel = [&](float v) { return static_cast<int>(std::lround(v * scale_)); };
    x_ = std::clamp(pixel(request.area.x), 0, std::max(0, frozen.size - 1));
    y_ = std::clamp(pixel(request.area.y), 0, std::max(0, frozenHeight - 1));
    cutWidth_ = std::clamp(pixel(request.area.width), 1, frozen.size - x_);
    cutHeight_ = std::clamp(pixel(request.area.height), 1, frozenHeight - y_);
    if (barInside()) strip_ = std::min(cutHeight_ / 2, pixel(barHeight + 2 * barGap));

    const std::size_t row = static_cast<std::size_t>(cutWidth_) * 4;
    pixels_.resize(row * static_cast<std::size_t>(cutHeight_));
    for (int y = 0; y < cutHeight_; ++y) {
        const std::size_t from = (static_cast<std::size_t>(y_ + y) * static_cast<std::size_t>(frozen.size) + static_cast<std::size_t>(x_)) * 4;
        std::copy_n(frozen.pixels.begin() + static_cast<std::ptrdiff_t>(from), row,
                    pixels_.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(y) * row));
    }
    stitcher_.add(pixels_, cutWidth_, cutHeight_);
    say("Scroll the page");
    nextFrame_ = Clock::now() + 200ms;

    zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
    // Not all of the keyboard: the window in the area can be scrolled with its own keys too.
    if (zwlr_layer_surface_v1_get_version(layer_) >= ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND_SINCE_VERSION)
        zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND);
    map();
}

ScrollCapture::~ScrollCapture() {
    if (wheel_) zwlr_virtual_pointer_v1_destroy(wheel_);
}

Rect ScrollCapture::barRect() const {
    const float w = request_.surfaceWidth, h = request_.surfaceHeight;
    const Rect& a = request_.area;
    const float width = std::min(barWidthFull, w - 24);
    const float x = std::round(std::clamp(a.x + (a.width - width) / 2, 12.0f, std::max(12.0f, w - width - 12)));
    if (a.y + a.height + barGap + barHeight + 12 <= h) return {x, a.y + a.height + barGap, width, barHeight};
    if (a.y - barGap - barHeight >= 12) return {x, a.y - barGap - barHeight, width, barHeight};
    const float middle = std::round(std::clamp(a.y + (a.height - barHeight) / 2, 12.0f, std::max(12.0f, h - barHeight - 12)));
    if (a.x + a.width + barGap + width + 12 <= w) return {a.x + a.width + barGap, middle, width, barHeight};
    if (a.x - barGap - width >= 12) return {a.x - barGap - width, middle, width, barHeight};
    return {x, std::min(a.y + a.height, h) - barGap - barHeight, width, barHeight};
}

bool ScrollCapture::barInside() const {
    const Rect bar = barRect();
    const Rect& a = request_.area;
    return bar.x < a.x + a.width && bar.x + bar.width > a.x && bar.y < a.y + a.height && bar.y + bar.height > a.y;
}

void ScrollCapture::say(std::string words, bool bad) {
    if (words == words_ && bad == bad_) return;
    words_ = std::move(words);
    bad_ = bad;
    requestRedraw();
}

void ScrollCapture::typed(const KeyPress& press) {
    if (press.kind == KeyPress::Kind::Enter) finish();
    else if (press.kind == KeyPress::Kind::Text && press.text == " ") setAuto(!auto_);
}

void ScrollCapture::finish() {
    if (ending_) return;
    ending_ = true;
    auto_ = false;
    hidden_ = true;
    frame_.reset();
    failures_ = 0;
    // The last picture is of the whole area, once the bar is gone from it.
    nextFrame_ = Clock::now() + (strip_ > 0 ? 180ms : 60ms);
    requestRedraw();
}

std::shared_ptr<Image> ScrollCapture::take() {
    auto image = std::make_shared<Image>();
    image->id = newImageId();
    image->version = 1;
    image->size = stitcher_.width();
    const int height = stitcher_.height();
    image->height = height == image->size ? 0 : height;
    image->pixels = stitcher_.take();
    return image;
}

// ---- Pictures -----------------------------------------------------------------------

int ScrollCapture::timeout() const {
    if (done_ || cancelled_ || gone()) return 0;
    const auto until = frame_ ? frameDeadline_ : nextFrame_;
    return std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(until - Clock::now()).count()));
}

void ScrollCapture::tick() {
    if (done_ || cancelled_) return;
    if (gone()) {
        cancelled_ = true;
        return;
    }
    const auto now = Clock::now();
    if (frame_ && (frame_->finished() || now >= frameDeadline_)) look();
    if (!frame_ && !done_ && now >= nextFrame_) {
        frame_ = grab_();
        frameDeadline_ = now + 1500ms;
    }
}

void ScrollCapture::look() {
    const std::unique_ptr<OutputCapture> frame = std::move(frame_);
    const auto now = Clock::now();
    const int height = ending_ ? cutHeight_ : cutHeight_ - strip_;
    if (!frame->finished() || frame->frame().width != frameWidth_ ||
        !capture::cut(frame->frame(), x_, y_, cutWidth_, height, pixels_)) {
        // The monitor may have changed. What there is so far is kept.
        nextFrame_ = now + 200ms;
        if (++failures_ >= 4) {
            if (ending_) done_ = true;
            else finish();
        }
        return;
    }
    failures_ = 0;
    const int before = stitcher_.height();
    const Stitcher::Step step = stitcher_.add(pixels_, cutWidth_, height, ending_);
    if (ending_) {
        done_ = true;
        return;
    }
    still_ = step == Stitcher::Step::Still ? still_ + 1 : 0;
    nextFrame_ = now + (still_ > 8 && !auto_ ? idleGap : frameGap);
    if (step == Stitcher::Step::Full) {
        finish();
        return;
    }
    if (stitcher_.height() != before) requestRedraw();
    if (step == Stitcher::Step::Lost) {
        if (!auto_) say("Too far at once: scroll back a little", true);
    } else if (bad_) {
        say("Scroll the page");
    }
    if (auto_) autoStep(step);
}

// ---- Scrolling by itself ------------------------------------------------------------

void ScrollCapture::setAuto(bool on) {
    if (ending_ || on == auto_ || !pointers_) return;
    auto_ = on;
    if (!on) {
        say("Scroll the page");
        return;
    }
    if (!wheel_) wheel_ = zwlr_virtual_pointer_manager_v1_create_virtual_pointer_with_output(pointers_, nullptr, output_);
    // The pointer goes where the wheel is to turn. Low in the area: the rows that are kept come from its middle, so
    // that whatever lights up under the pointer is not among them.
    const Rect& a = request_.area;
    const float bottom = a.height - static_cast<float>(strip_) / scale_;
    zwlr_virtual_pointer_v1_motion_absolute(wheel_, milliseconds(), static_cast<std::uint32_t>(std::lround(a.x + a.width / 2)),
                                            static_cast<std::uint32_t>(std::lround(a.y + bottom * 0.86f)),
                                            static_cast<std::uint32_t>(std::lround(request_.surfaceWidth)),
                                            static_cast<std::uint32_t>(std::lround(request_.surfaceHeight)));
    zwlr_virtual_pointer_v1_frame(wheel_);
    say("Scrolling");
    turned_ = 0;
    misses_ = retreats_ = 0;
    direction_ = 1;
    everMoved_ = upwards_ = false;
    notches_ = 1;
    still_ = 0;
    armedAt_ = stepAt_ = Clock::now() + 200ms;
    stepStart_ = stitcher_.position();
}

void ScrollCapture::turn(int notches) {
    const int way = (notches < 0 ? -1 : 1) * direction_;
    for (int i = 0; i < std::abs(notches); ++i) {
        // One at a time, as a wheel does.
        zwlr_virtual_pointer_v1_axis_source(wheel_, WL_POINTER_AXIS_SOURCE_WHEEL);
        zwlr_virtual_pointer_v1_axis_discrete(wheel_, milliseconds(), WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_int(15 * way), way);
        zwlr_virtual_pointer_v1_frame(wheel_);
    }
    turned_ = notches;
    stepStart_ = stitcher_.position();
    stepAt_ = Clock::now();
    still_ = 0;
}

void ScrollCapture::autoStep(Stitcher::Step step) {
    const auto now = Clock::now();
    if (now < armedAt_) return;
    // Pointing at the bar or beside the area stops the wheel, which would turn over the wrong thing.
    if (pointer_) {
        say("Paused: point into the area");
        stepAt_ = now;
        turned_ = 0;
        stepStart_ = stitcher_.position();
        return;
    }
    say("Scrolling");
    if (step == Stitcher::Step::Lost) {
        // Further than it can follow: a little back, and smaller steps from here on.
        if (now - stepAt_ < 450ms) return;
        if (++retreats_ > 5) {
            auto_ = false;
            say("Cannot follow this: scroll back a little", true);
            return;
        }
        const int back = std::max(1, std::abs(turned_) / 2);
        const int start = stepStart_;
        notches_ = std::max(1, notches_ / 2);
        turn(-back);
        turned_ = 0;
        stepStart_ = start;
        return;
    }
    // Until it has come to rest: many programs glide.
    if (still_ < 2) return;
    const int moved = stitcher_.position() - stepStart_;
    if (turned_ != 0 && moved == 0) {
        if (now - stepAt_ < 700ms) return;  // slow to start, or more of the page is being loaded
        ++misses_;
        if (everMoved_ ? misses_ >= 2 : misses_ >= 3) {
            if (everMoved_) {
                finish();  // the end of the page, or its beginning
            } else {
                auto_ = false;
                direction_ = 1;
                say("Nothing moves here: scroll it yourself");
            }
            return;
        }
        // Where the wheel is the other way round, a page at its start does not move either.
        if (!everMoved_) direction_ = -direction_;
        turn(1);
        return;
    }
    if (turned_ > 0 && moved < 0) {
        if (!everMoved_ && misses_ > 0) {
            upwards_ = true;  // it was at its end from the beginning, so it goes the other way
        } else if (!upwards_) {
            direction_ = -direction_;
            everMoved_ = true;
            turn(2);
            return;
        }
    }
    if (turned_ > 0) {
        everMoved_ = true;
        misses_ = 0;
        const float each = static_cast<float>(std::max(1, std::abs(moved))) / static_cast<float>(turned_);
        const float wanted = static_cast<float>(cutHeight_ - strip_) * 0.4f;
        notches_ = std::clamp(static_cast<int>(wanted / each), 1, std::max(1, std::min(notches_ * 3, 12)));
    }
    turn(notches_);
}

// ---- What is on it ------------------------------------------------------------------

void ScrollCapture::pointerButton(bool pressed) {
    if (pressed) {
        ui_.press();
    } else {
        const Control clicked = ui_.release();
        if (clicked.kind == ControlKind::ScrollDone) finish();
        else if (clicked.kind == ControlKind::ScrollCancel) cancel();
        else if (clicked.kind == ControlKind::ScrollAuto) setAuto(!auto_);
    }
    requestRedraw();
}

bool ScrollCapture::advance(float) { return false; }

void ScrollCapture::drawn() {
    // Everything but the area takes the pointer.
    const float w = request_.surfaceWidth, h = request_.surfaceHeight;
    const Rect& a = request_.area;
    std::vector<Rect> around{{0, 0, w, std::floor(a.y)},
                             {0, std::ceil(a.y + a.height), w, h - std::ceil(a.y + a.height)},
                             {0, 0, std::floor(a.x), h},
                             {std::ceil(a.x + a.width), 0, w - std::ceil(a.x + a.width), h}};
    std::erase_if(around, [](const Rect& rect) { return rect.width < 1 || rect.height < 1; });
    if (!hidden_) around.push_back(barRect());
    setInput(around);
}

Scene ScrollCapture::layout(Renderer&) {
    ScrollState state;
    state.area = request_.area;
    state.bar = barRect();
    state.hidden = hidden_;
    state.words = words_;
    state.bad = bad_;
    state.pictureWidth = stitcher_.width();
    state.pictureHeight = stitcher_.height();
    state.canAuto = pointers_ != nullptr;
    state.running = auto_;
    return layoutScroll(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
}
