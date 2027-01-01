// The launcher.
#include "widgets.hpp"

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

namespace {

constexpr float inset = launcherListInset;  // around the rows in their card, and the entries of the menu
constexpr float tileSize = 36;

// The first letter, for what has no picture; one of several bytes is kept whole.
std::string initial(const std::string& title) {
    std::size_t end = std::min<std::size_t>(1, title.size());
    while (end < title.size() && (static_cast<unsigned char>(title[end]) & 0xC0) == 0x80) ++end;
    std::string letter = title.substr(0, end);
    if (letter.size() == 1) letter[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(letter[0])));
    return letter;
}

struct LauncherView : Widgets {
    LauncherView(Builder& builder, const LauncherState& state) : Widgets(builder), state(state) {}

    void draw(float width, float height);

private:
    const LauncherState& state;
    Rect within{};  // where the pointer reaches what is drawn: a row half out of the list only by its other half

    Box touched(Box box, const Control& control, float radius, theme::Color over, float hover = theme::hoverLayer, float press = theme::pressLayer, bool enabled = true);
    Box field();
    Box query(bool typed);
    Box list();
    void rows(const Rect& area);
    Box nothing();
    Box line(const LauncherRow& row, int index);
    Box tile(const LauncherRow& row);
    std::vector<Box> setting(const LauncherRow::Setting& set, int index);
    Box toggle(const LauncherRow::Setting& set, const Control& control);
    Box value(const LauncherRow::Setting& set, const Control& control);
    Box pane(const LauncherPreview& shown);
    Box held(const LauncherPreview& shown);
    void menu(const Rect& panel);
};

// What can be clicked and has no colour of its own: only a tint under the pointer.
Box LauncherView::touched(Box box, const Control& control, float radius, theme::Color over, float hover, float press, bool enabled) {
    const float tint = enabled ? clamp01(hover * b.ui.hoverAmount(control) + press * b.ui.pressAmount(control)) : 0.0f;
    box.drawn([=, this](const Rect& r) {
        if (tint > 0.005f) shape(r, radius, faded(over, tint * alpha));
        const float top = std::max(r.y, within.y), bottom = std::min(r.y + r.height, within.y + within.height);
        if (enabled && bottom > top) b.scene.hits.push_back({{r.x, top, r.width, bottom - top}, control});
    });
    return box;
}

// ---- The search bar ----

Box LauncherView::field() {
    const bool typed = !state.query.empty();
    return filled(row(glyph("\U000F0349", 20, theme::primary).wide(40), Box().wide(2), query(typed).grow(), when(typed, [&] {
                          Box clear = touched(stack(glyph("\U000F0156", 16, theme::onPrimaryContainer)), {ControlKind::LauncherClear}, 18, theme::onPrimaryContainer);
                          return row(Box().wide(8), std::move(clear).wide(36).tall(36));
                      }))
                      .padded(0, typed ? 8 : 16, 0, 8).tall(launcherFieldHeight),
                  cardRadius, theme::primaryContainer);
}

Box LauncherView::query(bool typed) {
    if (!typed)
        return words("Search apps and windows, calculate, or type :shortcuts to see all the pages", text(theme::weightText, theme::onPrimaryContainer, 17), 0.75f);
    return Box([this](const Rect& r) {
        TextStyle style = launcherQueryStyle();
        style.color = theme::onPrimaryContainer;
        label(r, state.query, style, alpha, true);
        // The cursor is a line of its own, so it adds no space between the letters.
        if (state.selectToX > state.selectFromX) {
            const float to = std::min(state.selectToX, r.width);
            shape({r.x + state.selectFromX, r.y + 13, std::max(0.0f, to - state.selectFromX), r.height - 26}, 4, faded(theme::primary, 0.45f * alpha));
        } else if (state.caretShown && state.caretX <= r.width) {
            shape({r.x + state.caretX, r.y + (r.height - 22) / 2, 1.0f, 22}, 0.0f, faded(theme::onPrimaryContainer, alpha));
        }
    });
}

// ---- The list ----

// On its card, and clipped to its own area.
Box LauncherView::list() {
    return filled(stack(Box([this](const Rect& area) { rows(area); }), when(state.rows.empty(), [&] { return nothing(); })).padded(inset), cardRadius, theme::surfaceContainerHigh);
}

Box LauncherView::nothing() {
    return column(glyph("\U000F0349", 36, theme::outline).tall(44), words(state.empty, text(theme::weightText, theme::onSurfaceVariant, theme::textMd), 1, false).tall(24))
        .spaced(4).padded(0, 0, 32, 0).tall(104);
}

// It scrolls by any amount, and only the rows in view are made.
void LauncherView::rows(const Rect& area) {
    b.scene.listClip = within = area;
    b.layer = &b.scene.list;
    float y = b.whole(area.y - state.scroll);
    for (std::size_t i = 0; i < state.rows.size(); ++i) {
        const float tall = launcherRowHeightOf(state.rows[i]);
        if (y + tall >= area.y && y <= area.y + area.height) {
            Box one = line(state.rows[i], static_cast<int>(i));
            one.fit(tall);
            one.place({area.x, y, area.width, tall});
        }
        y += tall;
    }
    if (!state.footer.empty())
        label({area.x, y, area.width, launcherFooterHeight}, state.footer, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha * 0.7f);
    b.layer = nullptr;
}

// A row, and the heading there may be over it.
Box LauncherView::line(const LauncherRow& item, int index) {
    const bool selected = index == state.selected, set = item.setting.present, starred = item.favorite && !set;
    const bool calc = item.kind == LauncherRow::Kind::Calc;
    const theme::Color ink = selected ? theme::onSecondaryContainer : theme::onSurface;
    const theme::Color soft = selected ? theme::onSecondaryContainer : theme::onSurfaceVariant;

    Box title = words(item.title, text(calc ? theme::weightBold : theme::weightText, ink, calc ? 20 : theme::textLg));
    // Two lines are centred as a block.
    Box names = item.subtitle.empty() ? std::move(title)
                                      : column(std::move(title).tall(21), words(item.subtitle, text(theme::weightText, soft, theme::textSm), 0.8f).tall(16)).spaced(1).padded(9, 0, 0, 0);

    // A setting has no picture: its name leads.
    constexpr float radius = cardRadius - inset;
    Box inside = set ? row(std::move(names).grow(), Box().wide(item.setting.changed ? 12 : 16), setting(item.setting, index)).padded(0, 14, 0, 20)
                     : row(tile(item).wide(tileSize).tall(tileSize), Box().wide(14), std::move(names).grow(),
                           when(starred, [&] { return row(Box().wide(16), glyph("\U000F04CE", 18, theme::tertiary).wide(24)); }))
                           .padded(0, starred ? 12 : 16, 0, 12);
    Box card = touched(std::move(inside), {ControlKind::LauncherRow, std::to_string(index)}, radius, ink, 0.06f, 0.06f);
    if (selected) card = filled(stack(std::move(card)), radius, theme::secondaryContainer);
    return column(when(!item.section.empty(), [&] {
                      return column(words(item.section, text(theme::weightBold, theme::primary, theme::textSm)).tall(18)).padded(5, 14, 0, 14).tall(launcherSectionHeight);
                  }), std::move(card).tall(launcherRowHeight));
}

// Its picture, or a tile with a colour, an emoji, an icon or a letter.
Box LauncherView::tile(const LauncherRow& item) {
    if (item.icon) {
        return Box([this, &item](const Rect& r) { b.scene.list.pictures.push_back({r, item.cover ? 12.0f : 0.0f, item.icon, alpha, item.cover}); });
    }
    if (item.swatch) return filled(stack(filled(Box(), 11, *item.swatch)).padded(1), 12, theme::outline);
    const bool app = item.kind == LauncherRow::Kind::App, emoji = item.kind == LauncherRow::Kind::Emoji;
    const theme::Color ink = app ? theme::onPrimaryContainer : theme::onTertiaryContainer;
    Box sign = emoji || (!app && !item.glyph.empty()) ? glyph(item.glyph, emoji ? 22 : 20, ink) : words(initial(item.title), text(theme::weightBold, ink, 18), 1, false);
    return filled(stack(std::move(sign)), 12, app ? theme::primaryContainer : theme::tertiaryContainer);
}

// What a setting is changed with: a switch, or its value, which can be one of a few or a number with less and more.
std::vector<Box> LauncherView::setting(const LauncherRow::Setting& set, int index) {
    const auto control = [&](const char* what) { return Control{ControlKind::LauncherSetting, std::to_string(index) + ":" + what}; };
    const auto round = [&](const char* what, const char* icon, bool enabled) {
        return touched(stack(glyph(icon, 18, enabled ? theme::onSurfaceVariant : theme::outlineVariant)), control(what), 16, theme::onSurface, theme::hoverLayer,
                       theme::pressLayer, enabled).wide(32).tall(32);
    };
    std::vector<Box> parts;
    if (set.changed) {
        parts.push_back(round("reset", "\U000F054D", true));
        parts.push_back(Box().wide(8));
    }
    if (set.toggle) parts.push_back(toggle(set, control("toggle")).wide(52).tall(28));
    else if (set.choice) parts.push_back(value(set, control("edit")).wide(230).tall(32));
    else parts.push_back(row(round("minus", "\U000F0374", set.canLower), value(set, control("edit")).wide(112), round("plus", "\U000F0415", set.canRaise)).spaced(4).tall(32));
    return parts;
}

Box LauncherView::toggle(const LauncherRow::Setting& set, const Control& control) {
    const float knob = set.on ? 22 : 16;
    Box inside = row(when(set.on, space), filled(Box(), knob / 2, set.on ? theme::onPrimary : theme::outline).wide(knob).tall(knob)).padded(0, 4, 0, 6);
    return stack(filled(std::move(inside), 14, set.on ? theme::primary : theme::surfaceContainerHighest), touched(Box(), control, 14, theme::onSurface, 0.08f, 0.08f));
}

// The value is a button: a click on it is to type a number, or to pick from the menu.
Box LauncherView::value(const LauncherRow::Setting& set, const Control& control) {
    Box shown = words(set.value, text(theme::weightBold, set.editing || set.changed ? theme::primary : theme::onSurface, theme::textMd), 1, set.choice);
    Box inside = set.choice ? row(std::move(shown).grow(), glyph("\U000F0140", 18, theme::onSurfaceVariant).wide(24)).spaced(2).padded(0, 6, 0, 14) : stack(std::move(shown));
    const float tint = set.editing ? 0.0f : 1.0f;
    Box caret([this, &set](const Rect& r) {
        if (set.editing && set.caret) shape({r.x + r.width / 2 + set.editWidth / 2 + 1, r.y + 7, 1.5f, r.height - 14}, 0.75f, faded(theme::primary, alpha));
    });
    Box box = stack(filled(Box(), 16, theme::surfaceContainerHighest), touched(std::move(inside), control, 16, theme::onSurface, tint * theme::hoverLayer, tint * theme::pressLayer),
                    std::move(caret));
    if (set.editing) box.drawn([this](const Rect& r) { shape({r.x - 2, r.y - 2, r.width + 4, r.height + 4}, 18, faded(theme::primary, alpha)); });
    return box;
}

// ---- Beside the list: what the selected clipboard entry holds, and facts about it ----

Box LauncherView::pane(const LauncherPreview& shown) {
    std::vector<Box> facts;
    for (const auto& [name, what] : shown.info) {
        facts.push_back(row(words(name, text(theme::weightText, theme::onSurfaceVariant, theme::textMd)).wide(96), words(what, text(theme::weightText, theme::onSurface, theme::textMd)).grow())
                            .spaced(8).padded(0, 16).tall(20));
    }
    return filled(column(column(held(shown).grow()).padded(14, 14, 12, 14).grow(), filled(Box(), 0, theme::outlineVariant).tall(1), Box().tall(11), column(std::move(facts)).spaced(8))
                      .padded(0, 0, 14, 0),
                  cardRadius, theme::surfaceContainerHigh);
}

Box LauncherView::held(const LauncherPreview& shown) {
    if (shown.image && !shown.picture) return words(shown.loading ? "Loading…" : "No preview", text(theme::weightText, theme::onSurfaceVariant, theme::textMd), 1, false);
    if (shown.image) {
        return Box([this, &shown](const Rect& r) {
            const float wide = static_cast<float>(shown.picture->size);
            const float tall = static_cast<float>(shown.picture->height > 0 ? shown.picture->height : shown.picture->size);
            const float scale = std::min({r.width / wide, r.height / tall, 2.0f});
            const float w = std::round(wide * scale), h = std::round(tall * scale);
            b.scene.pictures.push_back({{b.whole(r.x + (r.width - wide * scale) / 2), b.whole(r.y + (r.height - tall * scale) / 2), w, h}, 8.0f, shown.picture, alpha, false});
        });
    }
    return Box([this, &shown](const Rect& r) {
        constexpr float lineHeight = 18;
        TextStyle style = text(theme::weightText, theme::onSurface, 13);
        style.family = "monospace";
        style.top = true;
        style.maxLines = std::max(1, static_cast<int>(r.height / lineHeight));
        label({r.x, r.y, r.width, static_cast<float>(style.maxLines) * lineHeight}, shown.text, style, alpha, true);
    });
}

// ---- The right-click menu, over everything ----

void LauncherView::menu(const Rect& panel) {
    std::vector<Box> entries;
    for (const LauncherMenuItem& entry : state.menu) {
        entries.push_back(touched(row(glyph(entry.glyph, 18, theme::onSurfaceVariant).wide(28), words(entry.label, launcherMenuStyle()).grow()).spaced(8).padded(0, 8),
                                  {ControlKind::LauncherMenuItem, entry.id}, theme::shapeMd, theme::onSurface, 0.08f, 0.06f).tall(40));
    }
    Box card = filled(column(std::move(entries)).padded(inset), theme::shapeLg, theme::surfaceContainerHighest).wide(state.menuWidth);
    card.fit(panel.height);
    // Where it was asked for, but inside the panel.
    const Rect at{b.whole(std::clamp(state.menuX, panel.x + 8, panel.x + panel.width - card.width() - 8)),
                  b.whole(std::clamp(state.menuY, panel.y + 8, panel.y + panel.height - card.height() - 8)), card.width(), card.height()};
    b.layer = &b.scene.top;
    within = at;
    shape({at.x - 1, at.y - 1, at.width + 2, at.height + 2}, theme::shapeLg + 1, faded(theme::outlineVariant, alpha));
    b.scene.hits.push_back({at, {ControlKind::Panel}});
    card.place(at);
    b.scene.popupPanels.push_back(at);
    b.layer = nullptr;
}

// A panel in the middle, made like the bar's popups: the search bar is its coloured card, and the rows lie on another.
void LauncherView::draw(float width, float height) {
    alpha = clamp01(state.present * 1.5f);
    const float lift = (1 - clamp01(state.present)) * 14;  // it settles down into place
    const Rect panel{b.whole((width - launcherPanelWidth) / 2), b.whole((height - launcherPanelHeight) / 2 + lift), launcherPanelWidth, launcherPanelHeight};
    within = panel;
    b.scene.pills.push_back(panel);
    b.scene.popupPanels.push_back(panel);
    b.scene.hits.push_back({panel, {ControlKind::Panel}});

    constexpr float gap = theme::audioGap;
    Box beside = state.preview ? row(list().wide(launcherPreviewListWidth + 2 * inset), pane(*state.preview).grow()) : row(list().grow());
    Box all = filled(column(field(), std::move(beside).spaced(gap).grow()).spaced(gap).padded(cardInset), theme::shapeXl, theme::surfaceContainer);
    all.fit(panel.height);
    all.place(panel);
    if (!state.menu.empty()) menu(panel);
}

}  // namespace

Scene layoutLauncher(float width, float height, const LauncherState& state, const Interaction& ui) {
    BarState around;
    around.atBottom = false;
    around.scale = state.scale;
    Builder b{around, ui, height, {}};
    if (state.present > 0.001f) LauncherView(b, state).draw(width, height);
    return std::move(b.scene);
}
