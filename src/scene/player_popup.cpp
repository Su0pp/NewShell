// The media popup: where its parts lie, the player switcher and the lyrics.
#include "popups.hpp"

using namespace drawing;

namespace {

constexpr float largeBar = 7;  // the visualizer's, in the popup
constexpr float timeWidth = 48;
constexpr float edge = 12;     // from the popup's edge

Box spot(Rect& place) {
    return Box([&place](const Rect& r) { place = r; });
}
Box spot(Rect& place, float size) { return spot(place).wide(size).tall(size); }

PlayerPlaces measured(PlayerPlaces& places, Box popup) {
    popup.fit(10000);
    places.width = popup.width();
    places.height = popup.height();
    popup.place({0, 0, places.width, places.height});
    return places;
}

}  // namespace

namespace drawing {

// The cover, and beside it the title, the visualizer and the switcher; under them the progress bar and the buttons.
PlayerPlaces plainPlayer() {
    PlayerPlaces at;
    Box beside = column(spot(at.title).tall(24), Box().tall(2), spot(at.byline).tall(20), Box().tall(6), spot(at.meter).tall(40), Box().tall(6), spot(at.players).tall(item))
                     .padded(6, 0, 0, 0).grow();
    Box bottom = row(spot(at.elapsed).wide(timeWidth), spot(at.progress).grow(), spot(at.length).wide(timeWidth), spot(at.previous, item), spot(at.play, item), spot(at.next, item))
                     .spaced(spacing).padded(0, edge, 0, 8).tall(item);
    return measured(at, column(row(spot(at.cover, 132), std::move(beside)).spaced(16).padded(0, edge, 0, edge), std::move(bottom))
                            .spaced(16).padded(edge, 0, rowBottom, 0).wide(theme::mediaPopupWidth));
}

// A big cover with the switcher, the title and the lyrics beside it; then the buttons with the visualizer, and the progress
// bar along the whole width.
PlayerPlaces lyricPlayer(bool big) {
    PlayerPlaces at;
    const float cover = big ? 292 : 232;
    Box beside = column(spot(at.players).tall(32), Box().tall(6), spot(at.title).tall(24), Box().tall(2), spot(at.byline).tall(20), Box().tall(4),
                        column(spot(at.lyrics).grow()).padded(0, 8, 0, 0).grow())
                     .wide(lyricWidth(big) + 8);
    // Centred under the cover.
    Box buttons = stack(row(spot(at.shuffle, 32), spot(at.previous, 40), spot(at.play, 48), spot(at.next, 40), spot(at.repeat, 32)).spaced(10).wide(32 + 40 + 48 + 40 + 32 + 4 * 10)).wide(cover);
    Box controls = row(std::move(buttons), spot(at.meter).tall(40).grow()).spaced(20).padded(0, 16, 0, edge).tall(48);
    Box bottom = row(spot(at.elapsed).wide(timeWidth), spot(at.progress).grow(), spot(at.length).wide(timeWidth)).spaced(spacing).padded(0, 8, 0, 8).tall(item);
    return measured(at, column(row(spot(at.cover, cover), std::move(beside)).spaced(20).padded(0, 16, 0, edge), Box().tall(20), std::move(controls), Box().tall(16), std::move(bottom))
                            .padded(edge, 0, rowBottom, 0));
}

Rect PlayerPopup::between(Rect PlayerPlaces::*part) const {
    const Rect &from = plain.*part, &to = lyric.*part;
    return {lerp(from.x, to.x, split), lerp(from.y, to.y, split), lerp(from.width, to.width, split), lerp(from.height, to.height, split)};
}

void PlayerPopup::draw(const Shown& shown, float wider) {
    const MediaState& now = b.state.media;
    // The text keeps one width per layout, so it is not laid out again while the popup grows.
    const auto line = [&](Rect PlayerPlaces::*part, const std::string& content, const TextStyle& style) {
        Rect place = onScreen(between(part));
        place.width = ((split > 0.5f ? lyric : plain).*part).width;
        label(place, content, style, shown.heading, true);
    };
    std::string byline = now.available ? now.artist : "Start a song to see it here";
    if (now.available && !now.album.empty()) byline += (byline.empty() ? "" : "  \u2022  ") + now.album;
    line(&PlayerPlaces::title, now.available ? now.title : "Nothing playing", text(theme::weightBold, theme::onSurface, theme::textLg));
    line(&PlayerPlaces::byline, byline, text(theme::weightText, theme::onSurfaceVariant));

    alpha = shown.players;
    Box switcher = players();
    const Rect chips = onScreen(between(&PlayerPlaces::players));
    switcher.fit(chips.height);
    switcher.place(chips);

    // The elapsed time, the bar and the length stay at the panel's bottom edge, and left of the buttons where those are beside
    // them: these keep to its right edge.
    const auto low = [&](Rect PlayerPlaces::*part) {
        Rect place = between(part);
        place.y = panel.height - rowBottom - item;
        return onScreen(place);
    };
    const bool seekable = now.canSeek && shown.progress > 0.5f;
    const std::optional<float> scrub = now.canSeek ? b.state.scrub : std::nullopt;
    const float fraction = scrub ? *scrub : now.length > 0 ? clamp01(static_cast<float>(now.position / now.length)) : 0.0f;
    const TextStyle time = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
    if (now.available) label(low(&PlayerPlaces::elapsed), duration(scrub ? *scrub * now.length : now.position), time, shown.progress);
    Rect length = low(&PlayerPlaces::length), bar = low(&PlayerPlaces::progress);
    length.x += wider;
    bar.width += wider;
    if (now.length > 0) label(length, duration(now.length), time, shown.progress);
    b.progress(bar, fraction, now.length > 0, seekable, shown.progress);

    // The visualizer grows in from its middle line.
    if (b.state.levels && shown.meter > 0) {
        const Rect area = onScreen(between(&PlayerPlaces::meter));
        b.meter(area, largeBar, area.height * shown.meter, shown.meter);
    }
}

// The player switcher: a connected button group, the selected one fully round.
Box PlayerPopup::players() {
    std::vector<const MediaState::Player*> players;
    for (const MediaState::Player& player : b.state.media.players) players.push_back(&player);
    constexpr std::size_t most = 3;
    if (players.size() > most) {
        // The selected one is always among those shown.
        const auto chosen = std::ranges::find_if(players, [](const MediaState::Player* p) { return p->selected; });
        if (chosen != players.end() && chosen - players.begin() >= std::ptrdiff_t{most}) players[most - 1] = *chosen;
        players.resize(most);
    }
    std::vector<Box> chips;
    for (const MediaState::Player* player : players) {
        const Control control{ControlKind::Player, player->id};
        const theme::Color fill = player->selected ? theme::secondaryContainer : theme::surfaceContainerHighest;
        const theme::Color ink = player->selected ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        const float inner = player->selected ? full : theme::shapeSm;
        const float start = b.pressedRadius(control, player == players.front() ? full : inner, theme::shapeXs);
        const float end = b.pressedRadius(control, player == players.back() ? full : inner, theme::shapeXs);
        chips.push_back(column(words(player->name, text(theme::weightBold, ink, theme::textSm), 1, false).grow()).padded(0, 8).grow().drawn([=, this](const Rect& r) {
            button(control, r, {start, end, end, start}, fill, ink, alpha);
        }));
    }
    // One by itself takes half.
    if (chips.size() == 1) chips.push_back(space());
    return row(std::move(chips)).spaced(2);
}

// The lyrics beside the player in the popup: the line being sung large and bright, the
// others smaller and fading with their distance from it. The list glides so that the
// sung line stays a little above the middle; the wheel moves it by hand for a while.
void PlayerPopup::lyrics(float opacity) {
    const BarState& state = b.state;
    const Interaction& ui = b.ui;
    Scene& scene = b.scene;
    const LyricList& list = state.lyrics;
    if (!list.lines || list.lines->text.empty() || !state.lyricRows ||
        state.lyricRows->size() != list.lines->text.size() || opacity <= 0.0f)
        return;
    constexpr float smallRow = 24, bigRow = 31;  // a wrapped row's height at 18 and 24 px
    constexpr float romanSmallRow = 18, romanBigRow = 20;
    constexpr float pad = 16;                    // above and below a line together
    const LyricLines& lines = *list.lines;
    const auto count = static_cast<int>(lines.text.size());
    Rect area = onScreen(lyric.lyrics);
    area.x += between(&PlayerPlaces::title).x - lyric.title.x;  // they come along with the title, and never stick out
    // While the panel is not that tall yet, they end above the progress bar.
    area.height = std::min(area.height, panel.y + panel.height - rowBottom - item - 8 - area.y);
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
        b.layer = &scene.top;  // over the lines
        alpha = opacity * away;
        Box button = resync();
        button.fit(36);
        button.place({area.x + area.width - 104, area.y + area.height - 36, 104, 36});
        b.layer = nullptr;
    }
}

Box PlayerPopup::resync() {
    const Control control{ControlKind::LyricSync};
    return row(glyph("\U000F04E6", 18, theme::onPrimaryContainer).wide(28), words("Resync", text(theme::weightBold, theme::onPrimaryContainer, theme::textMd)).grow())
        .spaced(4).padded(0, 8).drawn([this, control](const Rect& r) {
            const float tint = clamp01(theme::hoverLayer * b.ui.hoverAmount(control) + theme::pressLayer * b.ui.pressAmount(control));
            shape(r, b.pressedRadius(control, 18, theme::shapeMd), faded(theme::mix(theme::primaryContainer, theme::onPrimaryContainer, tint), alpha));
            if (b.ui.lyricsScrolled()) b.scene.hits.push_back({r, control});
        });
}

}  // namespace drawing
