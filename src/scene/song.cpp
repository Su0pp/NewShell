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
    constexpr float radius = theme::shapeXl;  // a popup's, and the cover sits in it like a card

    // Under the dimming: the cover, blurred.
    b.layer = nullptr;
    b.shapeOnScreen(card, radius, faded(theme::surfaceContainerHigh, alpha));
    if (song.blurred) b.scene.status.pictures.push_back({card, radius, song.blurred, alpha, true});  // filled, not stretched
    b.layer = &b.scene.deviceList;
    // Keeps the text readable whatever the cover looks like.
    const theme::Color accent = song.tint ? song.tint->accent : theme::primaryContainer;
    const theme::Color onAccent = song.tint ? song.tint->base : theme::onPrimaryContainer;
    b.shapeOnScreen(card, radius,
                    faded(song.tint ? song.tint->base : theme::surfaceContainer, (song.blurred ? 0.64f : 1.0f) * alpha));
    b.scene.pills.push_back(card);
    b.scene.hits.push_back({card, {ControlKind::SongCard}});

    const MediaState& now = song.media;
    constexpr float cover = songCardHeight - 2 * cardInset;
    const Rect art{x + cardInset, y + cardInset, cover, cover};
    if (now.art) {
        b.scene.deviceList.pictures.push_back({art, cardRadius, now.art, alpha});
    } else {
        b.shapeOnScreen(art, cardRadius, faded(theme::primaryContainer, alpha));
        b.label(art, theme::glyphMusic,
                {theme::fontIcon, 24, 400, faded(theme::onPrimaryContainer, alpha), true});
    }

    constexpr float side = 40, play = 48, gap = 6, controlsWidth = 2 * (side + gap) + play;
    const float controlsX = x + songCardWidth - (songCardHeight - play) / 2 - controlsWidth;
    const float textX = art.x + art.width + 16;
    const float textWidth = controlsX - 14 - textX;
    std::string detail = now.artist;
    if (!now.album.empty()) detail += (detail.empty() ? "" : "  \u2022  ") + now.album;
    // The artist in the cover's colour, as in the control centre.
    TextStyle by = text(theme::weightText, theme::onSurfaceVariant, theme::textMd);
    by.litBytes = now.artist.size();
    by.litColor = song.tint ? accent : theme::primary;
    b.label({textX, y + 20, textWidth, 22}, now.title,
            text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);
    b.label({textX, y + 45, textWidth, 18}, detail,
            by, alpha, true);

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
    const theme::Color quiet = faded(theme::onSurface, 0.1f);
    transport(ControlKind::Previous, side, controlsX, theme::glyphPrev, now.canPrevious, side / 2, quiet,
              theme::onSurface, 20);
    transport(ControlKind::Play, play, controlsX + side + gap, now.playing ? theme::glyphPause : theme::glyphPlay,
              now.canToggle, now.playing ? 16.0f : 24.0f, accent, onAccent, 24);
    transport(ControlKind::Next, side, controlsX + side + play + 2 * gap, theme::glyphNext, now.canNext, side / 2, quiet,
              theme::onSurface, 20);
    return std::move(b.scene);
}
