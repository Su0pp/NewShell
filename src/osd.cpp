#include "osd.hpp"

#include <algorithm>
#include <cmath>

#include "app.hpp"

namespace {

using namespace std::chrono_literals;

constexpr auto showFor = 1800ms;
// Above a bottom bar, and a little off the edge otherwise.
constexpr int barClearance = theme::barHeight + 2 * theme::barMargin - 4;

}  // namespace

Osd::Osd(App& app, wl_output* output, std::string outputName)
    : ShellWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-osd"), outputName_(std::move(outputName)) {
    width_ = static_cast<int>(osdSurfaceWidth);
    height_ = static_cast<int>(osdSurfaceHeight);
    place(edgeBottom, osdSurfaceWidth, osdSurfaceHeight);
    const int gap = app_.atBottom() ? barClearance + 14 : Settings::get().dock() != 0 ? 88 : 64;
    zwlr_layer_surface_v1_set_margin(layer_, 0, 0, gap, 0);
    setInput({});  // it never takes a click: everything goes through to what is below
    map();
}

void Osd::show(const OsdEvent& event) {
    const bool first = !drawn_ && event_.title.empty() && event_.glyph.empty() && present_.value() < 0.001f;
    const bool wasBar = event_.kind == OsdEvent::Kind::Volume;
    event_ = event;
    const bool isBar = event.kind == OsdEvent::Kind::Volume;
    if (isBar) {
        // A bar that was not on screen starts at its value instead of sliding to it.
        if (first || !wasBar || leaving_ || present_.value() < 0.5f) level_.jump(event.level);
        level_.setTarget(event.level);
    }
    if (first) bar_.jump(isBar ? 1.0f : 0.0f);
    bar_.setTarget(isBar ? 1.0f : 0.0f);
    leaving_ = false;
    present_.setTarget(1.0f);
    hideAt_ = std::chrono::steady_clock::now() + showFor;
    requestRedraw();
}

int Osd::timeout() const {
    if (leaving_) return -1;
    const auto left =
        std::chrono::ceil<std::chrono::milliseconds>(hideAt_ - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void Osd::update() {
    if (leaving_ || std::chrono::steady_clock::now() < hideAt_) return;
    leaving_ = true;
    present_.setTarget(0.0f);
    requestRedraw();
}

bool Osd::finished() const {
    return gone_ || (drawn_ && leaving_ && present_.resting() && present_.value() <= 0.01f);
}

void Osd::advance(float seconds) {
    present_.step(seconds);
    bar_.step(seconds);
    level_.step(seconds);
}

Scene Osd::layout(Renderer& renderer) {
    OsdState state;
    state.atBottom = app_.atBottom();
    state.present = present_.value();
    state.bar = bar_.value();
    state.level = level_.value();
    state.muted = event_.muted;
    state.on = event_.on;
    state.swatch = event_.swatch;
    state.glyph = event_.glyph;
    // Long text is cut with "…" so the card stays inside its surface.
    const float room = osdSurfaceWidth - 24 - osdCardWidthFor(0, 0);
    const auto fitted = [&](const std::string& text, const TextStyle& style) {
        if (renderer.textWidth(text, style) <= room) return text;
        std::size_t keep = text.size();
        std::string cut;
        while (keep > 0) {
            --keep;
            while (keep > 0 && (static_cast<unsigned char>(text[keep]) & 0xc0) == 0x80) --keep;  // not inside a character
            cut = text.substr(0, keep) + "…";
            if (renderer.textWidth(cut, style) <= room) return cut;
        }
        return std::string("…");
    };
    state.title = fitted(event_.title, osdTitleStyle());
    state.subtitle = fitted(event_.subtitle, osdSubtitleStyle());
    if (event_.kind == OsdEvent::Kind::Volume) {
        state.percent = event_.muted ? "Muted" : std::to_string(percentOf(event_.level)) + "%";
        state.glyph = event_.glyph.empty() ? osdVolumeGlyph(event_.level, event_.muted) : event_.glyph;
    }
    state.cardWidth = osdCardWidthFor(renderer.textWidth(state.title, osdTitleStyle()),
                                      renderer.textWidth(state.subtitle, osdSubtitleStyle()));
    return layoutOsd(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
}

