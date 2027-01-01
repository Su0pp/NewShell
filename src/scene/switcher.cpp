// The wallpaper switcher.
#include "builder.hpp"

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

}  // namespace

float switcherPanelWidth(float surfaceWidth) { return std::min(1500.0f, surfaceWidth - 32); }

float switcherPanelHeight(float surfaceWidth) {
    // The card with the pictures (and two lines under them), and the row below it.
    return std::round(300 * switcherScale(surfaceWidth) + 94) + theme::audioGap + switchRow + 2 * switchPad;
}

Scene layoutSwitcher(float width, float height, const SwitcherState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;  // it always sits at the bottom of its surface
    Builder b{dummy, ui, height, {}};
    const float sc = switcherScale(width);
    const float panelW = switcherPanelWidth(width);
    const float panelH = switcherPanelHeight(width);
    const float present = state.slide;
    if (present <= 0.001f) return std::move(b.scene);
    const float alpha = clamp01(present * 1.5f);

    const float px = std::round((width - panelW) / 2);
    const float py = height - switcherMargin - panelH + (1 - present) * (panelH + 2 * switcherMargin);
    const Rect panel{px, py, panelW, panelH};
    b.shapeOnScreen(panel, theme::shapeXl, faded(theme::surfaceContainer, alpha));
    const float rowY = py + panelH - switchPad - switchRow;
    const Rect stage{px + switchPad, py + switchPad, panelW - 2 * switchPad, rowY - theme::audioGap - py - switchPad};
    b.shapeOnScreen(stage, cardRadius, faded(theme::surfaceContainerHigh, alpha));
    b.scene.pills.push_back(panel);
    b.scene.popupPanels.push_back(panel);
    b.scene.hits.push_back({panel, {ControlKind::Panel}});

    // The carousel: the selected card big in the middle, the others smaller to each side.
    // Scaled so that two cards on each side fit inside the panel; the ones beyond fade out
    // before they would leave it.
    const float csc = std::min(sc, (stage.width / 2 - 12) / 811.0f);
    const std::array<float, 5> widths = {420 * csc, 294 * csc, 186 * csc, 118 * csc, 118 * csc};
    const float gap = 14 * csc;
    std::array<float, 5> centres{};
    for (std::size_t k = 0; k + 1 < widths.size(); ++k)
        centres[k + 1] = centres[k] + widths[k] / 2 + gap + widths[k + 1] / 2;
    const std::array<float, 5> opacities = {1, 1, 0.85f, 0.5f, 0};
    const float carouselHeight = 300 * sc + 20;
    const float cy = stage.y + 12 + carouselHeight / 2;
    const float middle = px + panelW / 2;

    std::vector<const SwitcherCard*> order;
    for (const SwitcherCard& card : state.cards) order.push_back(&card);
    std::ranges::sort(order, [&](const SwitcherCard* a, const SwitcherCard* c) {
        return std::abs(static_cast<float>(a->index) - state.position) >
               std::abs(static_cast<float>(c->index) - state.position);
    });
    for (const SwitcherCard* card : order) {
        const float d = static_cast<float>(card->index) - state.position;
        const float w = interpolate(widths, d);
        const float h = w * 0.625f;
        const float cx = middle + (d < 0 ? -1.0f : 1.0f) * interpolate(centres, d);
        // Fully inside its card or not at all.
        const float room = stage.width / 2 - 12 - (std::abs(cx - middle) + w / 2);
        const float cardAlpha = interpolate(opacities, d) * alpha * clamp01(room / (w * 0.5f));
        if (cardAlpha < 0.01f) continue;
        const Rect rect{cx - w / 2, cy - h / 2, w, h};
        const float radius = theme::shapeLg;
        const float near = clamp01(1 - std::abs(d) * 2);  // 1 for the one in the middle
        if (near > 0.01f) {
            const float grow = 4 * near;
            b.shapeOnScreen({rect.x - grow, rect.y - grow, rect.width + 2 * grow, rect.height + 2 * grow},
                            radius + grow, faded(theme::primary, near * alpha));
        }
        b.shapeOnScreen(rect, radius, faded(theme::surfaceContainerHighest, cardAlpha));
        if (card->thumbnail) b.scene.pictures.push_back({rect, radius, card->thumbnail, cardAlpha});
        const Control control{ControlKind::WallCard, std::to_string(card->index)};
        if (cardAlpha > 0.3f) b.scene.hits.push_back({rect, control});
        b.layer = &b.scene.top;
        const float hover = ui.hoverAmount(control);
        if (hover > 0.01f)
            b.shapeOnScreen(rect, radius, faded(theme::onSurface, 0.12f * hover * cardAlpha));
        if (card->active && w > 150 * sc) {
            const Rect tick{rect.x + rect.width - 38, rect.y + 10, 28, 28};
            b.shapeOnScreen(tick, 14, faded(theme::primary, cardAlpha));
            b.label(tick, theme::glyphCheck, iconSized(theme::onPrimary, 18), cardAlpha);
        }
        b.layer = nullptr;
    }

    // The name of the selected picture, and what is known about it.
    const float nameY = stage.y + 12 + carouselHeight + 2, nameX = stage.x + 16;
    const float textWidth = stage.width - 32;
    std::string title = state.name, detail = state.detail;
    if (state.count == 0) {
        title = state.total == 0 ? "No wallpapers found" : "Nothing matches";
        detail = state.total == 0 ? "Put pictures in " + state.folder : "Try another search";
    }
    b.label({nameX, nameY, textWidth, 26}, title,
            text(theme::weightBold, theme::onSurface, 20), alpha);
    b.label({nameX, nameY + 28, textWidth, 18}, detail,
            text(theme::weightText, theme::onSurfaceVariant), alpha);

    // The bottom row: the search field, the target monitor and the shuffle button.
    float right = px + panelW - switchPad;
    const Control shuffle{ControlKind::WallShuffle};
    const Rect shuffleRect{right - switchRow, rowY, switchRow, switchRow};
    b.buttonOnScreen(shuffle, shuffleRect, b.pressedRadius(shuffle, cardRadius, theme::shapeSm),
                     faded(theme::surfaceContainerHigh, alpha), theme::primary);
    b.label(shuffleRect, theme::glyphShuffle, iconSized(theme::primary, 20), alpha);
    right -= switchRow + theme::audioGap;
    for (std::size_t i = state.chips.size(); i-- > 0;) {
        const SwitcherChip& chip = state.chips[i];
        const float chipWidth = chip.id == "all" ? 124.0f : 104.0f;
        const Rect rect{right - chipWidth, rowY, chipWidth, switchRow};
        const Control control{ControlKind::WallTarget, chip.id};
        const theme::Color fill = chip.on ? theme::secondaryContainer : theme::surfaceContainerHigh;
        const theme::Color ink = chip.on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        b.buttonOnScreen(control, rect, b.pressedRadius(control, cardRadius, theme::shapeSm),
                         faded(fill, alpha), ink);
        b.label({rect.x + 8, rect.y, rect.width - 16, rect.height}, chip.label,
                text(theme::weightBold, ink, theme::textMd), alpha);
        right -= chipWidth + theme::audioGap;
    }
    const Rect field{px + switchPad, rowY, std::max(120.0f, right - (px + switchPad)), switchRow};
    b.shapeOnScreen(field, cardRadius, faded(theme::primaryContainer, alpha));
    TextStyle query = switcherQueryStyle();
    query.color = theme::onPrimaryContainer;
    b.scene.hits.push_back({field, {ControlKind::WallSearch}});
    b.label({field.x + 8, field.y, 40, field.height}, glyphScan, iconSized(theme::primary, 20), alpha);
    const Rect inside{field.x + 50, field.y, field.width - 66, field.height};
    if (state.query.empty()) {
        b.label(inside, "Search wallpapers", query, alpha * 0.75f, true);
    } else {
        if (state.selectToX > 0) {
            // Everything selected: a lit band behind the text, and no cursor.
            b.shapeOnScreen({inside.x - 2, field.y + 11, std::min(state.selectToX, inside.width) + 4, field.height - 22}, 4,
                            faded(theme::primary, 0.45f * alpha));
            b.label(inside, state.query, query, alpha, true);
        } else {
            b.label(inside, state.query + "\u258F", query, alpha, true);
        }
    }
    return std::move(b.scene);
}
