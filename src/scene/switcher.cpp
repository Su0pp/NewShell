// The wallpaper switcher.
#include "widgets.hpp"

using namespace drawing;

TextStyle switcherQueryStyle() { return text(theme::weightText, theme::onSurface, 16); }

namespace {

constexpr float switchPad = cardInset;
constexpr float switchRow = 52;  // the search bar and the buttons beside it

// Everything is drawn at this scale, so the carousel fits narrower screens.
float switcherScale(float surfaceWidth) {
    return std::clamp((switcherPanelWidth(surfaceWidth) - 48) / 1400, 0.5f, 1.15f);
}

// Straight lines between the table's entries, so cards glide as the position moves.
float interpolate(const std::array<float, 5>& table, float distance) {
    const float a = std::min(std::abs(distance), static_cast<float>(table.size()) - 1.001f);
    const int i = static_cast<int>(std::floor(a));
    return table[i] + (table[i + 1] - table[i]) * (a - static_cast<float>(i));
}

struct SwitcherView : Widgets {
    SwitcherView(Builder& builder, const SwitcherState& state, float scale) : Widgets(builder), state(state), sc(scale) {}

    void draw(float width, float height);

private:
    const SwitcherState& state;
    float sc;

    Box stage();
    void carousel(const Rect& r);
    void card(const SwitcherCard& card, const Rect& at, float strength, float near);
    Box search();
    Box query();
};

}  // namespace

float switcherPanelWidth(float surfaceWidth) { return std::min(1500.0f, surfaceWidth - 32); }

float switcherPanelHeight(float surfaceWidth) {
    // The card with the pictures (and two lines under them), and the row below it.
    return std::round(300 * switcherScale(surfaceWidth) + 94) + theme::audioGap + switchRow + 2 * switchPad;
}

namespace {

// ---- The pictures ----

// The carousel, and under it the name of the selected one and what is known about it.
Box SwitcherView::stage() {
    std::string title = state.name, detail = state.detail;
    if (state.count == 0) {
        title = state.total == 0 ? "No wallpapers found" : "Nothing matches";
        detail = state.total == 0 ? "Put pictures in " + state.folder : "Try another search";
    }
    return filled(column(Box([this](const Rect& r) { carousel(r); }).tall(300 * sc + 20),
                         column(words(title, text(theme::weightBold, theme::onSurface, 20), 1, false).tall(26), words(detail, text(theme::weightText, theme::onSurfaceVariant), 1, false).tall(18))
                             .spaced(2).padded(0, 16))
                      .spaced(2).padded(12, 0, 0, 0),
                  cardRadius, theme::surfaceContainerHigh);
}

// The selected card big in the middle, the others smaller to each side. Scaled so that two on each side fit inside the
// panel; the ones beyond fade out before they would leave it.
void SwitcherView::carousel(const Rect& r) {
    const float csc = std::min(sc, (r.width / 2 - 12) / 811.0f);
    const std::array<float, 5> widths = {420 * csc, 294 * csc, 186 * csc, 118 * csc, 118 * csc};
    const float gap = 14 * csc;
    std::array<float, 5> centres{};
    for (std::size_t k = 0; k + 1 < widths.size(); ++k)
        centres[k + 1] = centres[k] + widths[k] / 2 + gap + widths[k + 1] / 2;
    const std::array<float, 5> opacities = {1, 1, 0.85f, 0.5f, 0};

    // The nearer one lies over the one further out.
    const auto off = [&](const SwitcherCard* one) { return static_cast<float>(one->index) - state.position; };
    std::vector<const SwitcherCard*> order;
    for (const SwitcherCard& one : state.cards) order.push_back(&one);
    std::ranges::sort(order, [&](const SwitcherCard* a, const SwitcherCard* c) { return std::abs(off(a)) > std::abs(off(c)); });
    for (const SwitcherCard* one : order) {
        const float d = off(one), w = interpolate(widths, d), h = w * 0.625f, aside = interpolate(centres, d);
        // Fully inside or not at all.
        const float strength = interpolate(opacities, d) * alpha * clamp01((r.width / 2 - 12 - aside - w / 2) / (w * 0.5f));
        if (strength < 0.01f) continue;
        card(*one, {r.x + r.width / 2 + (d < 0 ? -aside : aside) - w / 2, r.y + r.height / 2 - h / 2, w, h}, strength, clamp01(1 - std::abs(d) * 2));
    }
}

// `near` is 1 for the one in the middle, which has a ring.
void SwitcherView::card(const SwitcherCard& card, const Rect& at, float strength, float near) {
    constexpr float radius = theme::shapeLg;
    if (near > 0.01f) {
        const float grow = 4 * near;
        shape({at.x - grow, at.y - grow, at.width + 2 * grow, at.height + 2 * grow}, radius + grow, faded(theme::primary, near * alpha));
    }
    shape(at, radius, faded(theme::surfaceContainerHighest, strength));
    if (card.thumbnail) b.scene.pictures.push_back({at, radius, card.thumbnail, strength});
    const Control control{ControlKind::WallCard, std::to_string(card.index)};
    if (strength > 0.3f) b.scene.hits.push_back({at, control});
    b.layer = &b.scene.top;
    const float hover = b.ui.hoverAmount(control);
    if (hover > 0.01f) shape(at, radius, faded(theme::onSurface, 0.12f * hover * strength));
    if (card.active && at.width > 150 * sc) {
        const Rect tick{b.whole(at.x + at.width - 38), b.whole(at.y + 10), 28, 28};
        shape(tick, 14, faded(theme::primary, strength));
        label(tick, theme::glyphCheck, iconSized(theme::onPrimary, 18), strength);
    }
    b.layer = nullptr;
}

// ---- The row under them ----

Box SwitcherView::search() {
    return row(glyph(glyphScan, 20, theme::primary).wide(40), query().grow()).spaced(2).padded(0, 16, 0, 8).drawn([this](const Rect& r) {
        shape(r, cardRadius, faded(theme::primaryContainer, alpha));
        b.scene.hits.push_back({r, {ControlKind::WallSearch}});
    });
}

Box SwitcherView::query() {
    TextStyle style = switcherQueryStyle();
    style.color = theme::onPrimaryContainer;
    if (state.query.empty()) return words("Search wallpapers", style, 0.75f);
    if (state.selectToX <= 0) return words(state.query + "\u258F", style);
    // Everything selected: a lit band behind the text, and no cursor.
    return Box([this, style](const Rect& r) {
        shape({r.x - 2, r.y + 11, std::min(state.selectToX, r.width) + 4, r.height - 22}, 4, faded(theme::primary, 0.45f * alpha));
        label(r, state.query, style, alpha, true);
    });
}

void SwitcherView::draw(float width, float height) {
    alpha = clamp01(state.slide * 1.5f);
    const float wide = switcherPanelWidth(width), tall = switcherPanelHeight(width);
    const Rect panel{b.whole((width - wide) / 2), b.whole(height - switcherMargin - tall + (1 - state.slide) * (tall + 2 * switcherMargin)), wide, tall};
    b.scene.pills.push_back(panel);
    b.scene.popupPanels.push_back(panel);
    b.scene.hits.push_back({panel, {ControlKind::Panel}});

    // The search field, which monitor it is for, and one picked at random.
    std::vector<Box> chips;
    for (const SwitcherChip& one : state.chips) {
        const theme::Color ink = one.on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        chips.push_back(pressed(stack(words(one.label, text(theme::weightBold, ink, theme::textMd), 1, false)).padded(0, 8), {ControlKind::WallTarget, one.id}, cardRadius,
                                one.on ? theme::secondaryContainer : theme::surfaceContainerHigh, ink).wide(one.id == "all" ? 124 : 104));
    }
    Box below = row(search().grow(), std::move(chips),
                    roundButton({ControlKind::WallShuffle}, switchRow, theme::glyphShuffle, 20, theme::surfaceContainerHigh, theme::primary, true, cardRadius))
                    .spaced(theme::audioGap).tall(switchRow);
    Box all = filled(column(stage().grow(), std::move(below)).spaced(theme::audioGap).padded(switchPad), theme::shapeXl, theme::surfaceContainer);
    all.fit(tall);
    all.place(panel);
}

}  // namespace

Scene layoutSwitcher(float width, float height, const SwitcherState& state, const Interaction& ui) {
    BarState around;
    around.atBottom = false;  // it always sits at the bottom of its surface
    around.scale = state.scale;
    Builder b{around, ui, height, {}};
    if (state.slide > 0.001f) SwitcherView(b, state, switcherScale(width)).draw(width, height);
    return std::move(b.scene);
}
