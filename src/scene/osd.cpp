// The on-screen display.
#include "builder.hpp"

using namespace drawing;

TextStyle osdTitleStyle() { return text(theme::weightBold, theme::onSurface, theme::textLg); }
TextStyle osdSubtitleStyle() { return text(theme::weightText, theme::onSurfaceVariant, theme::textSm); }
float osdCardWidthFor(float titleWidth, float subtitleWidth) {
    return std::ceil(10 + 44 + 12 + std::max(titleWidth, subtitleWidth) + 24);
}
const char* osdBluetoothGlyph(const std::string& kind) { return bluetoothGlyph(kind); }
const char* osdVolumeGlyph(float level, bool muted) { return volumeGlyph(level, muted); }

Scene layoutOsd(float width, float height, const OsdState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    if (state.present <= 0.001f) return std::move(b.scene);
    const float alpha = clamp01(state.present * 1.6f);
    const float mix = clamp01(state.bar);
    const float w = std::round(lerp(state.cardWidth, osdBarWidth, mix));
    const float h = std::round(lerp(osdCardHeight, 44.0f, mix));
    const float x = std::round((width - w) / 2);
    // Two pixels off the bottom, so the outline just outside the pill is not cut off.
    const float y = height - h - 2 + (1 - state.present) * 26;
    const float radius = h / 2;
    b.shapeOnScreen({x - 1, y - 1, w + 2, h + 2}, radius + 1, faded(theme::outlineVariant, alpha));
    b.shapeOnScreen({x, y, w, h}, radius, faded(theme::surface, alpha));

    // The card: an icon in a round tile, the title and a line under it.
    const float cardAlpha = alpha * clamp01(1 - mix * 2);
    if (cardAlpha > 0.002f) {
        const Rect tile{x + 10, y + (h - 44) / 2, 44, 44};
        b.shapeOnScreen(tile, 22,
                        faded(state.on ? theme::primaryContainer : theme::surfaceContainerHighest, cardAlpha));
        if (state.swatch) b.shapeOnScreen(tile, 22, faded(*state.swatch, cardAlpha));
        else b.label(tile, state.glyph,
                {theme::fontIcon, 22, 400,
                 faded(state.on ? theme::onPrimaryContainer : theme::onSurfaceVariant, cardAlpha), true});
        const float tx = tile.x + 44 + 12;
        const float tw = x + w - 12 - tx;
        TextStyle title = osdTitleStyle();
        title.color = faded(title.color, cardAlpha);
        TextStyle sub = osdSubtitleStyle();
        sub.color = faded(sub.color, cardAlpha);
        b.label({tx, y + 12, tw, 20}, state.title, title, 1.0f, true);
        b.label({tx, y + 33, tw, 17}, state.subtitle, sub, 1.0f, true);
    }

    // The bar: a track, a fill with the icon and the percentage, a handle at its end.
    const float barAlpha = alpha * clamp01(mix * 2 - 1);
    if (barAlpha > 0.002f) {
        const Rect inner{x + 4, y + 4, w - 8, h - 8};
        b.shapeOnScreen(inner, inner.height / 2, faded(theme::surfaceContainerHigh, barAlpha));
        const float level = clamp01(state.level);
        // The fill always holds the icon in a circle at its start and grows evenly from there, so every
        // step of the volume shows. Muted keeps the length of the volume it will come back to.
        const float minFill = inner.height;
        const float fillWidth = std::round(minFill + level * (inner.width - minFill));
        const Rect fill{inner.x, inner.y, fillWidth, inner.height};
        const float room = inner.x + inner.width - (fill.x + fill.width);
        // Near the end the handle fades and the fill's end rounds off like its start.
        const float ending = 1 - clamp01((room - 4) / 20);
        const float endRadius = lerp(6, fill.height / 2, ending);
        const theme::Color fillColor = state.muted ? theme::surfaceContainerHighest : theme::primary;
        const theme::Color ink = state.muted ? theme::onSurfaceVariant : theme::onPrimary;
        b.shapeOnScreen(fill, Radii{fill.height / 2, endRadius, endRadius, fill.height / 2},
                        faded(fillColor, barAlpha));
        b.label({fill.x + 4, fill.y, 28, fill.height}, state.glyph,
                {theme::fontIcon, 18, 400, faded(ink, barAlpha), true});
        const float handleAlpha = barAlpha * (1 - ending);
        const float handleX = fill.x + fill.width + 5;
        if (handleAlpha > 0.002f) {
            b.shapeOnScreen({handleX, inner.y + 5, 4, inner.height - 10}, 2,
                            faded(state.muted ? theme::outline : theme::primary, handleAlpha));
        }
        // The percentage sits in the fill when it fits there, otherwise on the track after the handle.
        const float textGuess = 10.0f * static_cast<float>(state.percent.size()) + 4;
        const bool inside = fill.width >= 34 + textGuess + 10;
        TextStyle percent = text(theme::weightBold, inside ? ink : theme::onSurfaceVariant, theme::textMd);
        percent.color = faded(percent.color, barAlpha);
        const float textX = inside ? fill.x + 34 : handleX + 4 + 10;
        b.label({textX, fill.y, std::max(0.0f, inside ? fill.width - 38 : inner.x + inner.width - 12 - textX),
                 fill.height},
                state.percent, percent, 1.0f, true);
        const float dotX = inner.x + inner.width - 16;
        const float busyTo = inside ? handleX + 4 : textX + textGuess;
        if (busyTo + 12 < dotX) {
            b.shapeOnScreen({dotX, inner.y + inner.height / 2 - 2.5f, 5, 5}, 2.5f,
                            faded(theme::onSurfaceVariant, barAlpha * 0.7f));
        }
    }
    return std::move(b.scene);
}
