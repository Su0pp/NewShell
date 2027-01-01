// The media popup: the player, its lyrics, the visualizer and the progress bar.
#include "builder.hpp"

using namespace drawing;

namespace {

constexpr float lyricsRight = 16;         // right column to the popup's edge

// In the player popup, between the artist and the player switcher.
constexpr float largeBar = 7;

}  // namespace

namespace drawing {

// The player popup's own contents: title, artist, the player switcher and the
// progress bar. `shown` is the panel on screen.
void Builder::player(const Rect& shown, float left, float transportX, float rowY,
                     const Fades& fades, float lyricsOpen) {
    const float split = clamp01(lyricsOpen);
    const float column = lerp(160, lyricsAt.textX, split);  // where the text starts
    // The text keeps one width per layout, so it is not laid out again while the popup grows.
    const float headerWidth = split > 0.5f
        ? theme::mediaPopupWidth + lyricsAt.extraWidth - lyricsAt.textX - lyricsRight
        : theme::mediaPopupWidth - 160 - 12;
    const MediaState& now = state.media;
    const float x = left + column;
    const float titleY = shown.y + lerp(18, 50, split);
    const float bylineY = shown.y + lerp(44, 76, split);

    label({x, titleY, headerWidth, 24}, now.available ? now.title : "Nothing playing",
          text(theme::weightBold, theme::onSurface, theme::textLg), fades.heading, true);
    const TextStyle byline = text(theme::weightText, theme::onSurfaceVariant);
    if (!now.available) {
        label({x, bylineY, headerWidth, 20}, "Start a song to see it here", byline, fades.heading,
              true);
    } else {
        std::string joined = now.artist;
        if (!now.album.empty()) joined += (joined.empty() ? "" : "  \u2022  ") + now.album;
        label({x, bylineY, headerWidth, 20}, joined, byline, fades.heading, true);
    }
    // Where the switcher and the visualizer go: stacked in the plain popup; with lyrics the
    // switcher is above the title and the visualizer runs along the bottom strip.
    const float fullWidth = theme::mediaPopupWidth + lyricsAt.extraWidth - lyricsAt.textX - lyricsRight;
    const float chipsX = lerp(160, lyricsAt.textX, split);
    const float chipsWidth = lerp(theme::mediaPopupWidth - 160 - 12, fullWidth, split);
    const float chipsY = lerp(switcherTop, 12, split);
    const float chipsHeight = lerp(item, 32, split);
    const float meterX = lerp(160, lyricsAt.textX, split);
    const float vizWidth = lerp(theme::mediaPopupWidth - 160 - 12, fullWidth, split);
    const float meterY = lerp(largeTop, lyricsAt.stripMid - largeHeight / 2, split);

    // Player switcher: a connected button group, the selected one fully round.
    std::vector<const MediaState::Player*> players;
    for (const MediaState::Player& player : now.players) players.push_back(&player);
    constexpr std::size_t shownPlayers = 3;
    if (players.size() > shownPlayers) {
        const auto chosen = std::ranges::find_if(
            players, [](const MediaState::Player* p) { return p->selected; });
        // The selected one is always among those shown.
        if (chosen != players.end() && chosen - players.begin() >= std::ptrdiff_t{shownPlayers})
            players[shownPlayers - 1] = *chosen;
        players.resize(shownPlayers);
    }
    constexpr float gap = 2;
    const int count = static_cast<int>(players.size());
    const float chipWidth =
        (chipsWidth - (std::max(count, 2) - 1) * gap) / std::max(count, 2);
    for (int i = 0; i < count; ++i) {
        const MediaState::Player& player = *players[i];
        const Control control{ControlKind::Player, player.id};
        const Rect rect{left + chipsX + i * (chipWidth + gap), shown.y + chipsY, chipWidth, chipsHeight};
        const theme::Color color = player.selected ? theme::secondaryContainer
                                                   : theme::surfaceContainerHighest;
        const theme::Color content =
            player.selected ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        const float inner = player.selected ? full : theme::shapeSm;
        const float startRadius =
            pressedRadius(control, i == 0 ? full : inner, theme::shapeXs);
        const float endRadius =
            pressedRadius(control, i == count - 1 ? full : inner, theme::shapeXs);
        const Radii radii{startRadius, endRadius, endRadius, startRadius};
        if (fades.players > 0.5f) {
            buttonOnScreen(control, rect, radii, faded(color, fades.players), content);
        } else {
            shapeOnScreen(rect, radii, faded(color, fades.players));
        }
        label({rect.x + 8, rect.y, rect.width - 16, rect.height}, player.name,
              text(theme::weightBold, content, theme::textSm), fades.players);
    }

    // Progress: elapsed time, the bar and the length, left of the controls.
    constexpr float timeWidth = 48;
    const float barLeft = left + 60;
    // With lyrics the buttons sit above the bar, which then runs the popup's whole width.
    const float barRight =
        lerp(left + transportX - 56,
             left + theme::mediaPopupWidth + split * lyricsAt.extraWidth - 60, split);
    const bool seekable = now.canSeek && fades.progress > 0.5f;
    const std::optional<float> scrub = now.canSeek ? state.scrub : std::nullopt;
    const float fraction =
        scrub ? *scrub
              : (now.length > 0 ? clamp01(static_cast<float>(now.position / now.length)) : 0.0f);

    const TextStyle timeStyle = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
    if (now.available) {
        label({barLeft - 4 - timeWidth, rowY, timeWidth, item},
              duration(scrub ? *scrub * now.length : now.position), timeStyle, fades.progress);
    }
    if (now.length > 0) {
        label({barRight + 4, rowY, timeWidth, item}, duration(now.length), timeStyle,
              fades.progress);
    }
    progress({barLeft, rowY, barRight - barLeft, item}, fraction, now.length > 0, seekable,
             fades.progress);

    // The visualizer grows in from its middle line.
    if (state.levels && fades.meter > 0) {
        meter({left + meterX, shown.y + meterY, vizWidth, largeHeight}, largeBar,
              largeHeight * fades.meter, fades.meter);
    }
}

// Lines at the edges of a list of lyrics fade out instead of being cut. The first and the last rest near an edge
// with nothing beyond it, and do not fade; nor does the line being sung.
float lyricEdge(float centre, const Rect& area, float above, float below, float depth, float sung) {
    const float upper = lerp(1.0f, clamp01((centre - area.y) / depth), clamp01(above / 16));
    const float lower = lerp(1.0f, clamp01((area.y + area.height - centre) / depth), clamp01(below / 16));
    return lerp(upper * lower, 1.0f, sung);
}

// The lyrics beside the player in the popup: the line being sung large and bright, the
// others smaller and fading with their distance from it. The list glides so that the
// sung line stays a little above the middle; the wheel moves it by hand for a while.
void Builder::lyricColumn(const Rect& shown, float left, float bottom, float opacity) {
    const LyricList& list = state.lyrics;
    if (!list.lines || list.lines->text.empty() || !state.lyricRows ||
        state.lyricRows->size() != list.lines->text.size() || opacity <= 0.0f)
        return;
    constexpr float smallRow = 24, bigRow = 31;  // a wrapped row's height at 18 and 24 px
    constexpr float romanSmallRow = 18, romanBigRow = 20;
    constexpr float pad = 16;                    // above and below a line together
    const LyricLines& lines = *list.lines;
    const auto count = static_cast<int>(lines.text.size());
    const float areaTop = shown.y + 100;  // below the title, artist and album
    const Rect area{left + lyricsAt.textX, areaTop, lyricsAt.textWidth,
                    std::min(bottom - 8, shown.y + lyricsAt.stripTop - 12) - areaTop};
    if (area.height < 40) return;

    const bool synced = lines.synced;
    const float position = synced ? ui.lyricPosition() : 0.0f;
    // Heights grow smoothly into the big size as the position reaches a line.
    std::vector<float> top(static_cast<std::size_t>(count) + 1, 0.0f), tall(count);
    for (int i = 0; i < count; ++i) {
        const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
        const float small = static_cast<float>(rows.small) * smallRow + romanRoom(rows.romanSmall, romanSmallRow) + pad;
        const float big = static_cast<float>(rows.large) * bigRow + romanRoom(rows.romanLarge, romanBigRow) + pad;
        const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
        tall[static_cast<std::size_t>(i)] = small + near * (big - small);
        top[static_cast<std::size_t>(i) + 1] = top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)];
    }
    const float total = top[static_cast<std::size_t>(count)];
    const float furthest = std::max(0.0f, total - area.height);
    // The middle of the line between the two the position is at, put at 40% of the height.
    const float at = std::clamp(position, 0.0f, static_cast<float>(count - 1));
    const int first = static_cast<int>(std::floor(at));
    const int second = std::min(first + 1, count - 1);
    const float mix = at - static_cast<float>(first);
    const auto middle = [&](int i) {
        return top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)] / 2;
    };
    // A line too tall for that starts at the top instead of above it.
    const auto start = [&](int i) { return std::min(middle(i) - area.height * 0.4f, top[static_cast<std::size_t>(i)]); };
    const float sung = synced ? std::clamp(lerp(start(first), start(second), mix), 0.0f, furthest)
                              : 0.0f;
    scene.lyricLeast = -sung;
    scene.lyricMost = furthest - sung;
    const float offset = std::clamp(sung + ui.lyricScroll(), 0.0f, furthest);

    const float away = clamp01(std::abs(ui.lyricScroll()) / 40);
    const bool seekable = synced && state.media.canSeek && state.media.length > 0;
    scene.hits.push_back({area, {ControlKind::LyricList}});
    const int nearest = synced ? static_cast<int>(std::lround(position)) : -1;
    for (int i = 0; i < count; ++i) {
        const float y = area.y + top[static_cast<std::size_t>(i)] - offset;
        const float height = tall[static_cast<std::size_t>(i)];
        if (y + height < area.y - 6 || y > area.y + area.height + 6) continue;
        const bool big = i == nearest;
        const float centre = y + height / 2;
        const Control control = seekable ? Control{ControlKind::LyricLine, std::to_string(i)}
                                         : Control{ControlKind::LyricList};
        const float hover = seekable ? clamp01(ui.hoverAmount(control)) : 0.0f;
        float base = 0.8f;
        if (synced) {
            const float distance = static_cast<float>(std::abs(i - nearest));
            base = big ? 1.0f : std::max(0.15f, 0.55f - 0.15f * (distance - 1));
            base = lerp(base, std::max(base, 0.65f), away);  // scrolled by hand: to be read
            if (!big) base = lerp(base, std::max(base, 0.85f), hover);
        }
        const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
        const float edge = lyricEdge(centre, area, offset, furthest - offset, 48, near * (1 - away));
        const float alpha = opacity * base * edge;
        if (alpha > 0.01f) {
            const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
            TextStyle style = lyricStyle(big);
            style.maxLines = std::max(1, big ? rows.large : rows.small);
            // Its share of the height, as that glides between the two sizes.
            const float romanTall = lerp(romanRoom(rows.romanSmall, romanSmallRow),
                                         romanRoom(rows.romanLarge, romanBigRow), near);
            if (romanTall > 0) {
                TextStyle under = lyricRomanStyle(big);
                under.maxLines = big ? rows.romanLarge : rows.romanSmall;
                if (big && i == list.index && list.current.wordLit) {
                    under.litBytes = list.current.romanLitBytes;
                    under.litColor = theme::primary;
                }
                label({area.x, y + height - pad / 2 - romanTall + romanGap, area.width, romanTall - romanGap}, lines.roman[static_cast<std::size_t>(i)], under, alpha, true);
            }
            std::string content = lines.text[static_cast<std::size_t>(i)];
            if (big) {
                style.color = list.current.wordLit ? theme::onSurfaceVariant : theme::primary;
                if (i == list.index && list.current.wordLit && list.current.text == content) {
                    style.litBytes = list.current.litBytes;
                    style.litColor = theme::primary;
                }
            }
            label({area.x, y + pad / 2, area.width, height - pad - romanTall}, std::move(content), style,
                  alpha, true);
        }
        if (seekable) {
            const float from = std::max(y, area.y), to = std::min(y + height, area.y + area.height);
            if (to > from) scene.hits.push_back({{area.x, from, area.width, to - from}, control});
        }
    }
    // Scrolled away from the song: a button takes them back at once.
    if (synced && away > 0.01f) {
        const Control control{ControlKind::LyricSync};
        const Rect pill{area.x + area.width - 104, area.y + area.height - 36, 104, 36};
        const float alpha = opacity * away;
        const theme::Color fill = theme::mix(theme::primaryContainer, theme::onPrimaryContainer,
                                             clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control)));
        layer = &scene.top;  // over the lines
        shapeOnScreen(pill, pressedRadius(control, 18, theme::shapeMd), faded(fill, alpha));
        if (ui.lyricsScrolled()) scene.hits.push_back({pill, control});
        label({pill.x + 8, pill.y, 28, pill.height}, "\U000F04E6", iconSized(theme::onPrimaryContainer, 18), alpha);
        label({pill.x + 40, pill.y, pill.width - 48, pill.height}, "Resync",
              text(theme::weightBold, theme::onPrimaryContainer, theme::textMd), alpha, true);
        layer = nullptr;
    }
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
