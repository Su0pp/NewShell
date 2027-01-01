// The window overview.
#include "builder.hpp"

using namespace drawing;

TextStyle overviewQueryStyle() { return text(theme::weightText, theme::onSurface, 16); }

namespace {

constexpr float overviewGap = 24;
constexpr float overviewTitleHeight = 44;
constexpr float overviewAspect = 0.64f;  // a preview's height over its width
constexpr float overviewSearchHeight = 52;
constexpr float overviewSearchBottom = 56;
constexpr float overviewSide = 80;       // room kept to each side of the grid
constexpr float overviewTileSpacing = 16;

}  // namespace

Rect OverviewGrid::frame(int index, float scroll) const {
    const int column = index % columns, row = index / columns;
    return {firstX + static_cast<float>(column) * (cardWidth + gap),
            firstY + static_cast<float>(row) * (cardHeight + titleHeight + gap) - scroll, cardWidth, cardHeight};
}

float overviewTileWidth(float surfaceWidth, int tiles) {
    const float room = surfaceWidth - 2 * overviewSide - overviewTileSpacing * static_cast<float>(std::max(0, tiles - 1));
    return std::clamp(std::floor(room / static_cast<float>(std::max(1, tiles))), 72.0f, 148.0f);
}

// bar-new's Overview.qml: as many columns as give the largest windows, never larger than the
// setting; too many for the room and they stay readable while the grid scrolls.
OverviewGrid overviewGrid(float width, float height, int count, float maxCardPercent, bool barAtBottom) {
    OverviewGrid grid;
    grid.gap = overviewGap;
    grid.titleHeight = overviewTitleHeight;
    grid.stripY = barAtBottom ? 28.0f : static_cast<float>(theme::barHeight + theme::barMargin) - 10;
    grid.searchY = height - overviewSearchBottom - overviewSearchHeight;
    const float top = grid.stripY + overviewTileLabel + overviewTileHeight + 24;
    const float bottom = grid.searchY - 24;
    grid.area = {overviewSide, top, std::max(100.0f, width - 2 * overviewSide), std::max(100.0f, bottom - top)};

    const int n = std::max(1, count);
    const float widest = width * maxCardPercent / 100;
    int bestColumns = 1;
    float best = 0;
    for (int c = 1; c <= n; ++c) {
        const int rows = (n + c - 1) / c;
        const float byWidth = (grid.area.width - static_cast<float>(c - 1) * grid.gap) / static_cast<float>(c);
        const float byHeight = ((grid.area.height - static_cast<float>(rows - 1) * grid.gap) / static_cast<float>(rows) -
                                grid.titleHeight) / overviewAspect;
        const float cw = std::min({byWidth, byHeight, widest});
        if (cw > best + 0.5f) {
            best = cw;
            bestColumns = c;
        }
    }
    if (best < 220) {
        bestColumns = std::max(1, static_cast<int>(std::floor((grid.area.width + grid.gap) / (220 + grid.gap))));
        best = 220;
    }
    grid.columns = std::max(1, std::min(bestColumns, n));
    grid.cardWidth = std::round(best);
    grid.cardHeight = std::round(grid.cardWidth * overviewAspect);
    const int rows = (n + grid.columns - 1) / grid.columns;
    grid.contentHeight = static_cast<float>(rows) * (grid.cardHeight + grid.titleHeight + grid.gap) - grid.gap;
    const float gridWidth = static_cast<float>(grid.columns) * (grid.cardWidth + grid.gap) - grid.gap;
    grid.firstX = std::round((width - gridWidth) / 2);
    grid.firstY = grid.contentHeight <= grid.area.height
                      ? std::round(grid.area.y + (grid.area.height - grid.contentHeight) / 2)
                      : grid.area.y;
    return grid;
}

Scene layoutOverview(float width, float height, const OverviewState& state, const Interaction& ui,
                     bool barAtBottom) {
    (void)barAtBottom;
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float present = clamp01(state.present);
    if (present <= 0.001f) return std::move(b.scene);
    const float alpha = present;

    // ---- The search field, and the chip for the monitors ----
    {
        const float fieldWidth = 440;
        const Rect field{std::round((width - fieldWidth) / 2), height - overviewSearchBottom - overviewSearchHeight,
                         fieldWidth, overviewSearchHeight};
        const bool typed = !state.query.empty();
        b.shapeOnScreen({field.x - 1, field.y - 1, field.width + 2, field.height + 2}, 27,
                        faded(typed ? theme::primary : theme::outlineVariant, alpha));
        b.shapeOnScreen(field, 26, faded(theme::surfaceContainerHigh, alpha));
        b.scene.hits.push_back({field, {ControlKind::OverviewSearch}});
        b.label({field.x + 14, field.y, 24, field.height}, glyphScan, iconSized(theme::onSurfaceVariant, 18), alpha);
        const Rect inside{field.x + 44, field.y, field.width - 60, field.height};
        if (typed) {
            b.label(inside, state.query, overviewQueryStyle(), alpha, true);
            // The cursor is a line of its own, so it adds no space between the letters.
            if (state.selectToX > state.selectFromX) {
                const float to = std::min(state.selectToX, inside.width);
                b.shapeOnScreen({inside.x + state.selectFromX, field.y + 13, std::max(0.0f, to - state.selectFromX), field.height - 26},
                                4, faded(theme::primary, 0.45f * alpha));
            } else if (state.caretX <= inside.width) {
                b.shapeOnScreen({inside.x + state.caretX, field.y + (field.height - 22) / 2, 1.0f, 22}, 0.0f,
                                faded(theme::onSurface, alpha));
            }
        } else {
            b.label(inside, "Search windows", text(theme::weightText, theme::onSurfaceVariant, 16), alpha * 0.8f, true);
            b.shapeOnScreen({inside.x, field.y + (field.height - 22) / 2, 1.0f, 22}, 0.0f, faded(theme::onSurface, alpha));
        }
        if (state.chip) {
            const float chipWidth = state.monitorOnly ? 124.0f : 128.0f;
            const Rect rect{field.x + field.width + 12, field.y + 6, chipWidth, 40};
            const Control control{ControlKind::OverviewChip};
            const theme::Color fill = state.monitorOnly ? theme::primaryContainer : theme::surfaceContainerHigh;
            const theme::Color ink = state.monitorOnly ? theme::onPrimaryContainer : theme::onSurfaceVariant;
            b.buttonOnScreen(control, rect, b.pressedRadius(control, 20, theme::shapeSm), faded(fill, alpha), ink);
            b.label({rect.x + 8, rect.y, rect.width - 16, rect.height},
                    state.monitorOnly ? "This monitor" : "All monitors", text(theme::weightBold, ink, 14), alpha);
        }
    }

    // ---- The workspace strip ----
    {
        const int count = static_cast<int>(state.tiles.size());
        const float tileWidth = overviewTileWidth(width, count);
        const float total = static_cast<float>(count) * tileWidth + overviewTileSpacing * static_cast<float>(std::max(0, count - 1));
        const float left = std::round((width - total) / 2);
        for (int i = 0; i < count; ++i) {
            const OverviewTile& tile = state.tiles[static_cast<std::size_t>(i)];
            const float x = left + static_cast<float>(i) * (tileWidth + overviewTileSpacing);
            const Control control{ControlKind::OverviewSpace, std::to_string(i)};
            const float hover = ui.hoverAmount(control);

            const float pillWidth = std::clamp(titleWidthGuess(tile.label, 7.4f) + 26, 60.0f, tileWidth);
            const Rect pill{std::round(x + (tileWidth - pillWidth) / 2), state.stripY, pillWidth, 26};
            b.shapeOnScreen(pill, theme::shapeFull,
                            faded(tile.selected ? theme::surfaceContainerHigh : theme::surface, tile.selected ? alpha : alpha * 0.55f));
            b.label({pill.x + 4, pill.y, pill.width - 8, pill.height}, tile.label,
                    text(theme::weightBold, tile.selected ? theme::onSurface : theme::onSurfaceVariant, 13), alpha);

            // A tile grows a little when a window is held over it.
            const float grow = 0.06f * tile.drop;
            Rect glass{x - tileWidth * grow / 2, state.stripY + overviewTileLabel - overviewTileHeight * grow / 2,
                       tileWidth * (1 + grow), overviewTileHeight * (1 + grow)};
            const float ring = tile.drop > 0.5f ? 3.0f : (tile.selected ? 2.0f : 1.0f);
            const theme::Color ringColor = tile.drop > 0.5f ? theme::onSurface : (tile.selected ? theme::primary : theme::outlineVariant);
            b.shapeOnScreen({glass.x - ring, glass.y - ring, glass.width + 2 * ring, glass.height + 2 * ring},
                            theme::shapeLg + ring, faded(ringColor, alpha));
            b.shapeOnScreen(glass, theme::shapeLg, faded(theme::surfaceContainerLow, alpha * 0.92f));
            if (hover > 0.01f) b.shapeOnScreen(glass, theme::shapeLg, faded(theme::onSurface, 0.07f * hover * alpha));
            b.scene.hits.push_back({glass, control});

            if (!tile.minis.empty()) {
                // The workspace as a picture: its windows where they sit on the monitor.
                const float boxMaxWidth = glass.width - 12, boxMaxHeight = glass.height - 12;
                const float boxWidth = tile.aspect > boxMaxWidth / boxMaxHeight ? boxMaxWidth : boxMaxHeight * tile.aspect;
                const float boxHeight = tile.aspect > boxMaxWidth / boxMaxHeight ? boxMaxWidth / tile.aspect : boxMaxHeight;
                const Rect box{glass.x + (glass.width - boxWidth) / 2, glass.y + (glass.height - boxHeight) / 2, boxWidth, boxHeight};
                for (const OverviewTile::Mini& mini : tile.minis) {
                    Rect r{box.x + mini.x * box.width, box.y + mini.y * box.height, mini.width * box.width,
                           mini.height * box.height};
                    // Kept inside the monitor's picture.
                    const float x2 = std::min(r.x + r.width, box.x + box.width), y2 = std::min(r.y + r.height, box.y + box.height);
                    r.x = std::max(r.x, box.x);
                    r.y = std::max(r.y, box.y);
                    r.width = x2 - r.x;
                    r.height = y2 - r.y;
                    if (r.width <= 0.5f || r.height <= 0.5f) continue;
                    b.shapeOnScreen({r.x - 1, r.y - 1, r.width + 2, r.height + 2}, 4, faded(theme::outline, alpha * 0.55f));
                    b.shapeOnScreen(r, 3, faded(theme::surfaceContainerHighest, alpha));
                    if (mini.image) b.scene.pictures.push_back({r, 3, mini.image, alpha, true});
                }
            } else {
                const int blocks = tile.all ? 4 : std::min(6, tile.windows);
                const int columns = tile.all ? 2 : std::max(1, static_cast<int>(std::ceil(std::sqrt(static_cast<float>(blocks)))));
                const bool few = tile.all || tile.windows <= 2;
                const float bw = tile.all ? 44.0f : (few ? 44.0f : 30.0f), bh = tile.all ? 22.0f : (few ? 30.0f : 22.0f);
                const int rows = (blocks + columns - 1) / columns;
                const float gridW = static_cast<float>(columns) * bw + static_cast<float>(columns - 1) * 6;
                const float gridH = static_cast<float>(rows) * bh + static_cast<float>(rows - 1) * 6;
                for (int k = 0; k < blocks; ++k) {
                    const Rect r{glass.x + (glass.width - gridW) / 2 + static_cast<float>(k % columns) * (bw + 6),
                                 glass.y + (glass.height - gridH) / 2 + static_cast<float>(k / columns) * (bh + 6), bw, bh};
                    b.shapeOnScreen(r, 5, faded(tile.selected ? theme::onSurface : theme::onSurfaceVariant,
                                                alpha * (tile.selected ? 0.9f : 0.6f)));
                }
            }
        }
    }

    // ---- The windows ----
    const Rect clip{0, state.gridArea.y - 10, width, state.gridArea.height + 20};
    b.scene.listClip = clip;
    b.layer = &b.scene.list;
    for (const OverviewCard& card : state.cards) {
        const float visible = clamp01(card.present) * alpha;
        if (visible < 0.01f) continue;
        const float grow = lerp(0.92f, 1.0f, clamp01(card.selected)) * lerp(0.94f, 1.0f, clamp01(card.present));
        const float cx = card.frame.x + card.frame.width / 2, cy = card.frame.y + card.frame.height / 2;
        const Rect box{cx - card.frame.width * grow / 2, cy - card.frame.height * grow / 2, card.frame.width * grow,
                       card.frame.height * grow};
        const float rowBottom = card.frame.y + card.frame.height + state.titleHeight;
        if (rowBottom < clip.y || card.frame.y > clip.y + clip.height) continue;
        const float opacity = card.dragged ? visible * 0.35f : visible;
        const bool selected = card.selected > 0.5f;

        // A window is its picture alone, with no frame around it: the selection shows in the
        // title below and in the card growing. Without a picture there is a plain card to stand on.
        Rect face = box;
        if (card.shot) {
            const float room = box.width, roomHeight = box.height;
            const float w = card.aspect > room / roomHeight ? room : roomHeight * card.aspect;
            const float h = card.aspect > room / roomHeight ? room / card.aspect : roomHeight;
            face = {std::round(box.x + (box.width - w) / 2), std::round(box.y + (box.height - h) / 2), std::round(w),
                    std::round(h)};
            b.scene.list.pictures.push_back({face, theme::shapeLg, card.shot, opacity, true});
        } else {
            b.shapeOnScreen(box, theme::shapeLg, faded(theme::surfaceContainer, opacity * 0.85f));
        }

        if (card.shot) {
            // drawn above
        } else if (card.icon) {
            const float size = std::min(72.0f * grow, std::min(box.width, box.height) * 0.5f);
            b.scene.list.pictures.push_back({{box.x + (box.width - size) / 2, box.y + (box.height - size) / 2, size, size},
                                             0.0f, card.icon, opacity, false});
        } else {
            std::string letter = "?";
            const std::string& source = card.appId.empty() ? card.title : card.appId;
            if (!source.empty()) {
                std::size_t end = 1;
                while (end < source.size() && (static_cast<unsigned char>(source[end]) & 0xc0) == 0x80) ++end;
                letter = source.substr(0, end);
                if (letter.size() == 1) letter[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(letter[0])));
            }
            b.label(box, letter, text(theme::weightBold, theme::onSurfaceVariant, 56), opacity);
        }

        // Under the preview: its title, which stands out on the selected window.
        const std::string& title = card.title.empty() ? card.appId : card.title;
        const float pillWidth = std::min(card.frame.width, titleWidthGuess(title, 8.2f) + 28);
        const Rect pill{std::round(cx - pillWidth / 2), card.frame.y + card.frame.height + 8, pillWidth, 30};
        if (selected) b.shapeOnScreen(pill, theme::shapeFull, faded(theme::surfaceContainerHigh, visible));
        b.label({card.frame.x, pill.y, card.frame.width, pill.height}, title,
                text(theme::weightBold, selected ? theme::onSurface : theme::onSurfaceVariant, 14),
                visible * (selected ? 1.0f : 0.75f));

        // Only the part inside the room takes the pointer.
        const float hitTop = std::max(face.y, clip.y), hitBottom = std::min(face.y + face.height, clip.y + clip.height);
        if (hitBottom > hitTop) {
            b.scene.hits.push_back({{face.x, hitTop, face.width, hitBottom - hitTop}, {ControlKind::OverviewCard, card.address}});
        }
        // The cross for closing it, on the selected one, once it is wholly in view.
        if (selected && !state.dragging && !card.dragged) {
            const Rect cross{face.x + face.width - 32 - 10, face.y + 10, 32, 32};
            if (cross.y >= clip.y && cross.y + cross.height <= clip.y + clip.height) {
                const Control control{ControlKind::OverviewClose, card.address};
                const float hover = ui.hoverAmount(control);
                b.scene.top.shapes.push_back({cross, theme::shapeFull,
                                              faded(theme::mix(theme::surface, theme::error, hover), visible * 0.9f)});
                b.scene.top.labels.push_back({cross, "×",
                                              text(theme::weightBold, theme::mix(theme::onSurface, theme::onError, hover), 22),
                                              visible, false});
                b.scene.hits.push_back({cross, control});
            }
        }
    }
    b.layer = nullptr;

    if (state.cards.empty() && !state.empty.empty()) {
        b.label({state.gridArea.x, state.gridArea.y, state.gridArea.width, state.gridArea.height}, state.empty,
                text(theme::weightBold, theme::onSurfaceVariant, 20), alpha);
    }

    // ---- The window being dragged to a workspace ----
    if (state.dragging) {
        b.layer = &b.scene.status;
        const float w = 220, h = std::clamp(w / state.dragAspect, 90.0f, 180.0f);
        const Rect ghost{state.dragX - w / 2, state.dragY - h / 2, w, h};
        b.shapeOnScreen({ghost.x - 2, ghost.y - 2, ghost.width + 4, ghost.height + 4}, theme::shapeLg + 2, faded(theme::primary, 0.95f));
        b.shapeOnScreen(ghost, theme::shapeLg, faded(theme::primaryContainer, 0.95f));
        if (state.dragShot) {
            const float room = w - 8, roomHeight = h - 8;
            const float pw = state.dragAspect > room / roomHeight ? room : roomHeight * state.dragAspect;
            const float ph = state.dragAspect > room / roomHeight ? room / state.dragAspect : roomHeight;
            b.scene.status.pictures.push_back({{ghost.x + (w - pw) / 2, ghost.y + (h - ph) / 2, pw, ph}, 10, state.dragShot, 0.92f, true});
        }
        const float pillWidth = std::min(w + 40, titleWidthGuess(state.dragTitle, 7.8f) + 28);
        const Rect pill{ghost.x + (w - pillWidth) / 2, ghost.y + h + 8, pillWidth, 28};
        b.shapeOnScreen(pill, theme::shapeFull, faded(theme::primaryContainer, 0.95f));
        b.label(pill, state.dragTitle, text(theme::weightBold, theme::onPrimaryContainer, 13), 1.0f);
        b.layer = nullptr;
    }
    return std::move(b.scene);
}
