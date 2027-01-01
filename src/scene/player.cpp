// What the popup, the control centre and the lock screen share of a player: the visualizer, the progress bar and the lyrics' styles.
#include "builder.hpp"

using namespace drawing;

namespace drawing {

// Lines at the edges of a list of lyrics fade out instead of being cut. The first and the last rest near an edge
// with nothing beyond it, and do not fade; nor does the line being sung.
float lyricEdge(float centre, const Rect& area, float above, float below, float depth, float sung) {
    const float upper = lerp(1.0f, clamp01((centre - area.y) / depth), clamp01(above / 16));
    const float lower = lerp(1.0f, clamp01((area.y + area.height - centre) / depth), clamp01(below / 16));
    return lerp(upper * lower, 1.0f, sung);
}

// Visualizer bars spread over an area, growing both ways from its middle. They
// shrink to dots when the music stops. `height` is that of a full bar.
void Builder::meter(const Rect& area, float barWidth, float height, float opacity) {
    constexpr int count = config::visualizerBars;
    const float step = (area.width - barWidth) / (count - 1);
    const float playing = clamp01(ui.playing());
    const float middle = area.y + area.height / 2;
    for (int i = 0; i < count; ++i) {
        const float level = (*state.levels)[i] * playing;
        const float tall = barWidth + level * std::max(0.0f, height - barWidth);
        // Bass sits in the middle in cava's stereo layout: blue there, shading
        // to purple at both ends.
        const float outward = std::abs(2.0f * i / (count - 1) - 1);
        shapeOnScreen({area.x + i * step, middle - tall / 2, barWidth, tall}, barWidth / 2,
                      faded(theme::mix(theme::primary, theme::secondary, outward), opacity));
    }
    scene.meters.push_back(area);
}

// A Material 3 Expressive slider: a thick track split by a thin handle.
void Builder::progress(const Rect& area, float fraction, bool known, bool seekable,
                       float opacity, theme::Color accent, theme::Color rest) {
    constexpr float thickness = 8;
    constexpr float handle = theme::sliderHandle;
    constexpr float handleHeight = 22;
    constexpr float gap = 4;  // between the handle and the track

    const Control control{ControlKind::Seek};
    if (seekable) scene.hits.push_back({area, control});

    const float y = area.y + (area.height - thickness) / 2;
    // Inner ends are squarer than outer ones.
    const auto segment = [&](float from, float to, bool startsOuter, bool endsOuter,
                             theme::Color color) {
        if (to - from < 1) return;
        const float start = startsOuter ? thickness / 2 : 2;
        const float end = endsOuter ? thickness / 2 : 2;
        shapeOnScreen({from, y, to - from, thickness}, {start, end, end, start},
                      faded(color, opacity));
    };

    const float centre = area.x + handle / 2 + fraction * (area.width - handle);
    if (!known) {
        segment(area.x, area.x + area.width, true, true, theme::surfaceContainerHighest);
        return;
    }
    // Without a handle the two parts simply meet with a small gap.
    const float clearance = seekable ? handle / 2 + gap : gap / 2;
    segment(area.x, centre - clearance, true, false, accent);
    segment(centre + clearance, area.x + area.width, false, true, rest);
    if (!seekable) return;

    // The handle narrows while held and grows a little under the pointer.
    const bool held = ui.scrubbing();
    const float thin = held ? 2.0f : handle;
    const float tall = handleHeight + 4 * clamp01(ui.hoverAmount(control));
    shapeOnScreen({centre - thin / 2, area.y + (area.height - tall) / 2, thin, tall}, thin / 2,
                  faded(accent, opacity));
}

}  // namespace drawing

TextStyle lyricStyle(bool current) {
    return text(theme::weightBold, theme::onSurface, current ? 24 : 18);
}

TextStyle lyricRomanStyle(bool current) {
    return text(theme::weightText, theme::onSurfaceVariant, current ? 15 : 13);
}
std::shared_ptr<const std::vector<LyricRows>> measureLyrics(const Renderer& measure, const LyricLines& lines, float width, bool lock,
                                                             bool romanized) {
    auto rows = std::make_shared<std::vector<LyricRows>>();
    const auto style = lock ? lockLyricStyle : lyricStyle;
    for (std::size_t i = 0; i < lines.text.size(); ++i) {
        LyricRows row{measure.textLines(lines.text[i], style(false), width), measure.textLines(lines.text[i], style(true), width)};
        if (romanized && i < lines.roman.size() && !lines.roman[i].empty()) {
            row.romanSmall = std::max(1, measure.textLines(lines.roman[i], lyricRomanStyle(false), width));
            row.romanLarge = std::max(1, measure.textLines(lines.roman[i], lyricRomanStyle(true), width));
        }
        rows->push_back(row);
    }
    return rows;
}
TextStyle lockLyricStyle(bool current) {
    return text(theme::weightBold, theme::onSurface, current ? 24 : 15);
}
