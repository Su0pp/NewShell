// The launcher.
#include "builder.hpp"

using namespace drawing;

TextStyle launcherQueryStyle() { return text(theme::weightText, theme::onSurface, 17); }
TextStyle launcherValueStyle() { return text(theme::weightBold, theme::onSurface, theme::textMd); }
TextStyle launcherMenuStyle() { return text(theme::weightText, theme::onSurface, theme::textMd); }

float launcherRowHeightOf(const LauncherRow& row) {
    return launcherRowHeight + (row.section.empty() ? 0.0f : launcherSectionHeight);
}

float launcherRowTop(const std::vector<LauncherRow>& rows, int index) {
    float top = 0;
    for (int i = 0; i < index && i < static_cast<int>(rows.size()); ++i)
        top += launcherRowHeightOf(rows[static_cast<std::size_t>(i)]);
    return top;
}

float launcherContentHeight(const std::vector<LauncherRow>& rows, bool footer) {
    return launcherRowTop(rows, static_cast<int>(rows.size())) + (footer ? launcherFooterHeight : 0.0f);
}

// A panel in the middle, made like the bar's popups: the search bar is its coloured card, and the rows lie on another.
Scene layoutLauncher(float width, float height, const LauncherState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float present = state.present;
    if (present <= 0.001f) return std::move(b.scene);
    const float alpha = clamp01(present * 1.5f);
    const float lift = (1 - clamp01(present)) * 14;  // it settles down into place
    constexpr float pad = cardInset, gap = theme::audioGap;

    const Rect panel{std::round((width - launcherPanelWidth) / 2), std::round((height - launcherPanelHeight) / 2 + lift),
                     launcherPanelWidth, launcherPanelHeight};
    b.shapeOnScreen(panel, theme::shapeXl, faded(theme::surfaceContainer, alpha));
    b.scene.pills.push_back(panel);
    b.scene.popupPanels.push_back(panel);
    b.scene.hits.push_back({panel, {ControlKind::Panel}});

    // The search bar.
    const Rect field{panel.x + pad, panel.y + pad, panel.width - 2 * pad, launcherFieldHeight};
    b.shapeOnScreen(field, cardRadius, faded(theme::primaryContainer, alpha));
    TextStyle query = launcherQueryStyle();
    query.color = theme::onPrimaryContainer;
    b.label({field.x + 8, field.y, 40, field.height}, "\U000F0349", iconSized(theme::primary, 20), alpha);
    const bool typed = !state.query.empty();
    const float textLeft = field.x + 8 + 40 + 2;
    const float textRight = field.x + field.width - (typed ? 8 + 36 + 8 : 16);
    const Rect inside{textLeft, field.y, textRight - textLeft, field.height};
    if (typed) {
        b.label(inside, state.query, query, alpha, true);
        // The cursor is a line of its own, so it adds no space between the letters.
        if (state.selectToX > state.selectFromX) {
            const float to = std::min(state.selectToX, inside.width);
            b.shapeOnScreen({inside.x + state.selectFromX, field.y + 13, std::max(0.0f, to - state.selectFromX), field.height - 26},
                            4, faded(theme::primary, 0.45f * alpha));
        } else if (state.caretShown && state.caretX <= inside.width) {
            b.shapeOnScreen({inside.x + state.caretX, field.y + (field.height - 22) / 2, 1.0f, 22}, 0.0f,
                            faded(theme::onPrimaryContainer, alpha));
        }
        const Rect clear{field.x + field.width - 8 - 36, field.y + 8, 36, 36};
        const Control control{ControlKind::LauncherClear};
        const float tint = clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control));
        if (tint > 0.01f) b.shapeOnScreen(clear, 18, faded(theme::onPrimaryContainer, tint * alpha));
        b.scene.hits.push_back({clear, control});
        b.label(clear, "\U000F0156", iconSized(theme::onPrimaryContainer, 16), alpha);
    } else {
        b.label(inside, "Search apps and windows, calculate, or type :shortcuts to see all the pages",
                text(theme::weightText, theme::onPrimaryContainer, 17), alpha * 0.75f, true);
    }

    // The list on its card, clipped to its own area.
    constexpr float inset = launcherListInset, rowRadius = cardRadius - inset;
    const Rect area{panel.x + pad + inset, panel.y + launcherListTop,
                    state.preview ? launcherPreviewListWidth : panel.width - 2 * (pad + inset), launcherListHeight};
    const Rect listCard{area.x - inset, area.y - inset, area.width + 2 * inset, area.height + 2 * inset};
    b.shapeOnScreen(listCard, cardRadius, faded(theme::surfaceContainerHigh, alpha));
    b.scene.listClip = area;
    if (state.rows.empty()) {
        b.label({area.x, area.y + area.height / 2 - 52, area.width, 44}, "\U000F0349", iconSized(theme::outline, 36), alpha);
        b.label({area.x, area.y + area.height / 2 - 4, area.width, 24}, state.empty,
                text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha);
    }
    // Beside the list: what the selected clipboard entry holds, and facts about it.
    if (state.preview) {
        const LauncherPreview& shown = *state.preview;
        const float paneX = listCard.x + listCard.width + gap;
        const Rect pane{paneX, listCard.y, panel.x + panel.width - pad - paneX, listCard.height};
        b.shapeOnScreen(pane, cardRadius, faded(theme::surfaceContainerHigh, alpha));
        const float rows = static_cast<float>(shown.info.size());
        const float infoHeight = rows > 0 ? rows * 20 + (rows - 1) * 8 : 0.0f;
        const float infoTop = pane.y + pane.height - 14 - infoHeight;
        const float boxHeight = std::max(40.0f, infoTop - 24 - (pane.y + 14));
        const Rect box{pane.x + 14, pane.y + 14, pane.width - 28, boxHeight};
        if (shown.image) {
            if (shown.picture) {
                const float w = static_cast<float>(shown.picture->size);
                const float h = static_cast<float>(shown.picture->height > 0 ? shown.picture->height : shown.picture->size);
                const float scale = std::min({box.width / w, box.height / h, 2.0f});
                const Rect fit{std::round(box.x + (box.width - w * scale) / 2), std::round(box.y + (box.height - h * scale) / 2),
                               std::round(w * scale), std::round(h * scale)};
                b.scene.pictures.push_back({fit, 8.0f, shown.picture, alpha, false});
            } else {
                b.label(box, shown.loading ? "Loading…" : "No preview",
                        text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha);
            }
        } else {
            constexpr float lineHeight = 18;
            TextStyle style = text(theme::weightText, theme::onSurface, 13);
            style.family = "monospace";
            style.top = true;
            style.maxLines = std::max(1, static_cast<int>(box.height / lineHeight));
            b.label({box.x, box.y, box.width, static_cast<float>(style.maxLines) * lineHeight}, shown.text, style, alpha, true);
        }
        b.shapeOnScreen({pane.x, infoTop - 12, pane.width, 1}, 0.0f, faded(theme::outlineVariant, alpha));
        float iy = infoTop;
        for (const auto& [name, value] : shown.info) {
            b.label({pane.x + 16, iy, 96, 20}, name, text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);
            b.label({pane.x + 16 + 104, iy, pane.width - 32 - 104, 20}, value,
                    text(theme::weightText, theme::onSurface, theme::textMd), alpha, true);
            iy += 28;
        }
    }
    b.layer = &b.scene.list;
    float y = area.y - state.scroll;
    for (std::size_t i = 0; i < state.rows.size(); ++i) {
        const LauncherRow& row = state.rows[i];
        const float full = launcherRowHeightOf(row);
        if (y + full < area.y || y > area.y + area.height) {
            y += full;
            continue;
        }
        if (!row.section.empty()) {
            b.label({area.x + 14, y + 6 - 1, area.width - 28, 18}, row.section,
                    text(theme::weightBold, theme::primary, theme::textSm), alpha, true);
        }
        const Rect card{area.x, y + (row.section.empty() ? 0.0f : launcherSectionHeight), area.width, launcherRowHeight};
        const bool selected = static_cast<int>(i) == state.selected;
        const Control control{ControlKind::LauncherRow, std::to_string(i)};
        if (selected) b.shapeOnScreen(card, rowRadius, faded(theme::secondaryContainer, alpha));
        const float feedback = clamp01(0.06f * ui.hoverAmount(control) + 0.06f * ui.pressAmount(control));
        if (feedback > 0.005f)
            b.shapeOnScreen(card, rowRadius,
                            faded(selected ? theme::onSecondaryContainer : theme::onSurface, feedback * alpha));
        // Only the part of the row inside the list takes the pointer.
        const float hitTop = std::max(card.y, area.y), hitBottom = std::min(card.y + card.height, area.y + area.height);
        if (hitBottom > hitTop) b.scene.hits.push_back({{card.x, hitTop, card.width, hitBottom - hitTop}, control});

        const Rect tile{card.x + 12, card.y + 10, 36, 36};
        const bool tertiary = row.kind != LauncherRow::Kind::App;
        if (row.setting.present) {
            // A setting has no picture: its name leads.
        } else if (row.icon) {
            b.scene.list.pictures.push_back({tile, row.cover ? 12.0f : 0.0f, row.icon, alpha, row.cover});
        } else {
            b.shapeOnScreen(tile, 12, faded(tertiary ? theme::tertiaryContainer : theme::primaryContainer, alpha));
            const theme::Color ink = tertiary ? theme::onTertiaryContainer : theme::onPrimaryContainer;
            if (row.swatch) {
                b.shapeOnScreen(tile, 12, faded(theme::outline, alpha));
                b.shapeOnScreen({tile.x + 1, tile.y + 1, tile.width - 2, tile.height - 2}, 11, faded(*row.swatch, alpha));
            } else if (row.kind == LauncherRow::Kind::Emoji) {
                // The emoji in its own colours (from the emoji font), a symbol in the tile's.
                b.label(tile, row.glyph, iconSized(ink, 22), alpha);
            } else if (!row.glyph.empty() && row.kind != LauncherRow::Kind::App) {
                b.label(tile, row.glyph, iconSized(ink, 20), alpha);
            } else {
                std::string letter = row.title.empty() ? std::string{} : row.title.substr(0, 1);
                // A multi-byte first letter is kept whole.
                for (std::size_t k = 1; k < row.title.size() && (static_cast<unsigned char>(row.title[k]) & 0xC0) == 0x80; ++k)
                    letter += row.title[k];
                if (letter.size() == 1) letter[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(letter[0])));
                b.label(tile, letter, text(theme::weightBold, ink, 18), alpha);
            }
        }
        float textRightEdge = card.x + card.width - 16;
        if (row.setting.present) {
            const LauncherRow::Setting& set = row.setting;
            const auto press = [&](const Rect& rect, const char* what, const std::string& glyph, bool enabled) {
                const Control control{ControlKind::LauncherSetting, std::to_string(i) + ":" + what};
                const float tint = enabled ? clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control)) : 0.0f;
                if (tint > 0.01f) b.shapeOnScreen(rect, rect.height / 2, faded(theme::onSurface, tint * alpha));
                if (enabled && rect.y >= area.y && rect.y + rect.height <= area.y + area.height) b.scene.hits.push_back({rect, control});
                b.label(rect, glyph, iconSized(enabled ? theme::onSurfaceVariant : theme::outlineVariant, 18), alpha);
            };
            float right = card.x + card.width - 14;
            if (set.toggle) {
                const Rect track{right - 52, card.y + 14, 52, 28};
                const Control control{ControlKind::LauncherSetting, std::to_string(i) + ":toggle"};
                b.shapeOnScreen(track, 14, faded(set.on ? theme::primary : theme::surfaceContainerHighest, alpha));
                if (!set.on) b.shapeOnScreen({track.x + 2, track.y + 2, track.width - 4, track.height - 4}, 12, faded(theme::surfaceContainerHighest, alpha));
                const float knob = set.on ? 22.0f : 16.0f;
                const float knobX = set.on ? track.x + track.width - 4 - knob : track.x + 6;
                b.shapeOnScreen({knobX, track.y + (track.height - knob) / 2, knob, knob}, knob / 2,
                                faded(set.on ? theme::onPrimary : theme::outline, alpha));
                const float tint = clamp01(0.08f * ui.hoverAmount(control) + 0.08f * ui.pressAmount(control));
                if (tint > 0.01f) b.shapeOnScreen(track, 14, faded(theme::onSurface, tint * alpha));
                if (track.y >= area.y && track.y + track.height <= area.y + area.height) b.scene.hits.push_back({track, control});
                right = track.x - 8;
            } else {
                // The value is a button: click it to type a number, or to pick from the menu.
                const Control edit{ControlKind::LauncherSetting, std::to_string(i) + ":edit"};
                const auto field = [&](const Rect& box, bool chevron) {
                    const float tint = clamp01(theme::hoverLayer * ui.hoverAmount(edit) + theme::pressLayer * ui.pressAmount(edit));
                    if (set.editing) b.shapeOnScreen({box.x - 2, box.y - 2, box.width + 4, box.height + 4}, 18, faded(theme::primary, alpha));
                    b.shapeOnScreen(box, 16, faded(theme::surfaceContainerHighest, alpha));
                    if (tint > 0.01f && !set.editing) b.shapeOnScreen(box, 16, faded(theme::onSurface, tint * alpha));
                    if (box.y >= area.y && box.y + box.height <= area.y + area.height) b.scene.hits.push_back({box, edit});
                    const theme::Color ink = set.editing || set.changed ? theme::primary : theme::onSurface;
                    const Rect text_{box.x + (chevron ? 14.0f : 0.0f), box.y, box.width - (chevron ? 46.0f : 0.0f), box.height};
                    b.label(text_, set.value, text(theme::weightBold, ink, theme::textMd), alpha, chevron);
                    if (chevron) b.label({box.x + box.width - 30, box.y, 24, box.height}, "\U000F0140", iconSized(theme::onSurfaceVariant, 18), alpha);
                    if (set.editing && set.caret) {
                        b.shapeOnScreen({text_.x + text_.width / 2 + set.editWidth / 2 + 1, box.y + 7, 1.5f, box.height - 14}, 0.75f,
                                        faded(theme::primary, alpha));
                    }
                };
                if (set.choice) {
                    const Rect box{right - 230, card.y + 12, 230, 32};
                    field(box, true);
                    right = box.x - 8;
                } else {
                    const Rect plus{right - 32, card.y + 12, 32, 32};
                    press(plus, "plus", "\U000F0415", set.canRaise);
                    const Rect box{plus.x - 4 - 112, card.y + 12, 112, 32};
                    field(box, false);
                    const Rect minus{box.x - 4 - 32, card.y + 12, 32, 32};
                    press(minus, "minus", "\U000F0374", set.canLower);
                    right = minus.x - 8;
                }
            }
            if (set.changed) {
                const Rect undo{right - 32, card.y + 12, 32, 32};
                press(undo, "reset", "\U000F054D", true);
                right = undo.x - 4;
            }
            textRightEdge = right - 8;
        }
        if (row.favorite) {
            b.label({card.x + card.width - 12 - 24, card.y + 16, 24, 24}, "\U000F04CE", iconSized(theme::tertiary, 18), alpha);
            textRightEdge = card.x + card.width - 12 - 24 - 16;
        }
        const theme::Color ink = selected ? theme::onSecondaryContainer : theme::onSurface;
        const theme::Color soft = selected ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        const float textX = row.setting.present ? card.x + 20 : tile.x + tile.width + 14;
        const bool calc = row.kind == LauncherRow::Kind::Calc;
        const int titleSize = calc ? 20 : theme::textLg;
        if (row.subtitle.empty()) {
            b.label({textX, card.y, textRightEdge - textX, card.height}, row.title,
                    text(calc ? theme::weightBold : theme::weightText, ink, titleSize), alpha, true);
        } else {
            // Two lines, centred as a block: the title 21 high, the subtitle 16, one apart.
            b.label({textX, card.y + 9, textRightEdge - textX, 21}, row.title,
                    text(calc ? theme::weightBold : theme::weightText, ink, titleSize), alpha, true);
            b.label({textX, card.y + 31, textRightEdge - textX, 16}, row.subtitle,
                    text(theme::weightText, soft, theme::textSm), alpha * 0.8f, true);
        }
        y += full;
    }
    if (!state.footer.empty()) {
        b.label({area.x, y, area.width, launcherFooterHeight}, state.footer,
                text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha * 0.7f);
    }

    // The right-click menu, over everything.
    b.layer = &b.scene.top;
    if (!state.menu.empty()) {
        constexpr float item = 40;
        const float menuWidth = state.menuWidth;
        const float menuHeight = static_cast<float>(state.menu.size()) * item + 2 * inset;
        const float mx = std::clamp(state.menuX, panel.x + 8, panel.x + panel.width - menuWidth - 8);
        const float my = std::clamp(state.menuY, panel.y + 8, panel.y + panel.height - menuHeight - 8);
        const Rect card{mx, my, menuWidth, menuHeight};
        b.shapeOnScreen({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeLg + 1,
                        faded(theme::outlineVariant, alpha));
        b.shapeOnScreen(card, theme::shapeLg, faded(theme::surfaceContainerHighest, alpha));
        b.scene.hits.push_back({card, {ControlKind::Panel}});
        float iy = card.y + inset;
        for (const LauncherMenuItem& entry : state.menu) {
            const Rect rect{card.x + inset, iy, card.width - 2 * inset, item};
            const Control control{ControlKind::LauncherMenuItem, entry.id};
            const float feedback = clamp01(0.08f * ui.hoverAmount(control) + 0.06f * ui.pressAmount(control));
            if (feedback > 0.005f) b.shapeOnScreen(rect, theme::shapeMd, faded(theme::onSurface, feedback * alpha));
            b.scene.hits.push_back({rect, control});
            b.label({rect.x + 8, rect.y, 28, rect.height}, entry.glyph, iconSized(theme::onSurfaceVariant, 18), alpha);
            b.label({rect.x + 44, rect.y, rect.width - 52, rect.height}, entry.label,
                    text(theme::weightText, theme::onSurface, theme::textMd), alpha, true);
            iy += item;
        }
        b.scene.popupPanels.push_back(card);
    }
    b.layer = nullptr;
    return std::move(b.scene);
}
