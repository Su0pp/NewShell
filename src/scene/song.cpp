// The card that announces a new song.
#include "builder.hpp"

using namespace drawing;

Scene layoutSong(float width, float height, const SongState& song, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;  // the card reads top down whichever edge it is at
    Builder b{dummy, ui, height, {}};
    const float present = song.present;
    const float alpha = clamp01(present * 1.4f);
    // It comes from the bar's edge: down from the top, up from the bottom.
    const float slide = (1 - present) * (songCardHeight + 2 * songSurfaceMargin);
    const float x = std::round((width - songCardWidth) / 2);
    const float y = song.atBottom ? height - songSurfaceMargin - songCardHeight + slide
                                  : songSurfaceMargin - slide;
    const Rect card{x, y, songCardWidth, songCardHeight};
    constexpr float radius = songCardHeight / 2;

    // Under the dimming: the cover, blurred.
    b.layer = nullptr;
    b.shapeOnScreen(card, radius, faded(theme::surfaceContainerHigh, alpha));
    if (song.blurred) b.scene.status.pictures.push_back({card, radius, song.blurred, alpha, true});  // filled, not stretched
    b.layer = &b.scene.deviceList;
    // Keeps the text readable whatever the cover looks like.
    const theme::Color accent = song.tint ? song.tint->accent : theme::primaryContainer;
    const theme::Color onAccent = song.tint ? song.tint->base : theme::onPrimaryContainer;
    b.shapeOnScreen(card, radius,
                    faded(song.tint ? song.tint->base : theme::surface, (song.blurred ? 0.64f : 0.62f) * alpha));
    b.scene.pills.push_back(card);
    b.scene.hits.push_back({card, {ControlKind::SongCard}});

    const MediaState& now = song.media;
    const Rect art{x + 13, y + (songCardHeight - 58) / 2, 58, 58};
    if (now.art) {
        b.scene.deviceList.pictures.push_back({art, theme::shapeMd, now.art, alpha});
    } else {
        b.shapeOnScreen(art, theme::shapeMd, faded(theme::primaryContainer, alpha));
        b.label(art, theme::glyphMusic,
                {theme::fontIcon, 24, 400, faded(theme::onPrimaryContainer, alpha), true});
    }

    constexpr float controlsWidth = 38 + 4 + 48 + 4 + 38;
    const float controlsX = x + songCardWidth - 20 - controlsWidth;
    const float textX = art.x + art.width + 16;
    const float textWidth = controlsX - 14 - textX;
    std::string detail = now.artist;
    if (!now.album.empty()) detail += (detail.empty() ? "" : "  \u2022  ") + now.album;
    b.label({textX, y + 20, textWidth, 22}, now.title,
            text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);
    b.label({textX, y + 45, textWidth, 18}, detail,
            text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);

    const auto transport = [&](ControlKind kind, float size, float left, const char* glyph,
                               bool enabled, float shapeRadius, theme::Color fill,
                               theme::Color ink, float glyphSize) {
        const Rect rect{left, y + (songCardHeight - size) / 2, size, size};
        const Control control{kind};
        const float round = b.pressedRadius(control, shapeRadius, theme::shapeSm);
        if (enabled) {
            b.buttonOnScreen(control, rect, round, faded(fill, alpha), ink);
        } else if (fill.a > 0) {
            b.shapeOnScreen(rect, round, faded(fill, alpha));
        }
        b.label(rect, glyph, {theme::fontIcon, glyphSize, 400, faded(ink, alpha * (enabled ? 1.0f : 0.38f)), true});
    };
    const theme::Color none = faded(theme::onSurface, 0.0f);
    transport(ControlKind::Previous, 38, controlsX, theme::glyphPrev, now.canPrevious, 19, none,
              theme::onSurface, 20);
    transport(ControlKind::Play, 48, controlsX + 42, now.playing ? theme::glyphPause : theme::glyphPlay,
              now.canToggle, now.playing ? 24.0f : 16.0f, accent, onAccent, 24);
    transport(ControlKind::Next, 38, controlsX + 42 + 52, theme::glyphNext, now.canNext, 19, none,
              theme::onSurface, 20);
    return std::move(b.scene);
}
