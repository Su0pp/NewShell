// The dock, and the popup over one of its apps.
#include "widgets.hpp"

using namespace drawing;

namespace {

constexpr float iconShare = 38.0f / 52.0f;  // an app's icon in its place
constexpr float cardInside = 8;             // around the picture of a window

struct DockView : Widgets {
    DockView(Builder& builder, const DockState& state) : Widgets(builder), state(state) {}

    Rect panel(float width, float height);
    Rect popup(float height);

private:
    const DockState& state;

    // From the edge of the screen inwards, whichever that is.
    float inwards(float distance, float tall, float height) const { return b.whole(state.top ? distance : height - distance - tall); }
    void put(Box box, const Rect& at) {
        box.fit(at.height);
        box.place(at);
    }
    Box launcher();
    Box app(const DockIcon& icon, bool held);
    Box sign(const DockIcon& icon, float size);
    Box card(const DockCard& window, const DockPopup& shown);
    Box shot(const DockCard& window, const DockPopup& shown);
};

// The first letter, for an app without an icon.
std::string initial(const std::string& name) {
    std::size_t end = std::min<std::size_t>(1, name.size());
    while (end < name.size() && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) ++end;
    return name.substr(0, end);
}

// ---- The panel ----

// The apps are not in a row of boxes: each glides to its own place as others come, go and are dragged.
Rect DockView::panel(float width, float height) {
    const float middle = std::round(width / 2), size = state.cell, step = size + dock::gap;
    const bool others = state.apps > state.pins;
    const float full = 2 * dock::padding + static_cast<float>(1 + state.apps) * step - dock::gap + (others ? dock::separator : 0);
    // It reaches as far as what is on it.
    float left = -full / 2, right = full / 2;
    for (const DockIcon& icon : state.icons) {
        right = std::max(right, icon.x + size * std::min(1.0f, icon.present) + dock::padding);
        if (!icon.leaving) left = std::min(left, icon.x - step - dock::padding);
    }
    left = b.whole(middle + left), right = b.whole(middle + right);
    const float away = (1 - state.shown) * (dock::depth + 8);
    const Rect at{left, inwards(dock::margin - away, dock::panelHeight, height), right - left, dock::panelHeight};
    if (state.shown <= 0.01f) return at;

    shape({at.x - 1, at.y - 1, at.width + 2, at.height + 2}, 21, faded(theme::outlineVariant, 0.55f));
    shape(at, 20, theme::surfaceContainer);
    b.scene.hits.push_back({at, {ControlKind::Panel}});
    const float y = at.y + (at.height - size) / 2;
    put(launcher(), {at.x + dock::padding, y, size, size});
    if (others && state.held.empty()) {
        const float line = middle - full / 2 + dock::padding + static_cast<float>(1 + state.pins) * step + (dock::separator - dock::gap) / 2;
        shape({b.whole(line), at.y + 14, 1, at.height - 28}, 0, theme::outlineVariant);
    }
    const DockIcon* dragged = nullptr;
    for (const DockIcon& icon : state.icons) {
        if (icon.key == state.held) dragged = &icon;
        else put(app(icon, false), {b.whole(middle + icon.x), y, size, size});
    }
    if (dragged) {
        b.layer = &b.scene.top;
        put(app(*dragged, true), {b.whole(state.heldX - size / 2), y, size, size});
        b.layer = nullptr;
    }
    return at;
}

Box DockView::launcher() {
    const Control control{ControlKind::DockLauncher};
    const float over = b.ui.hoverAmount(control);
    const theme::Color fill = theme::mix(theme::primaryContainer, theme::onPrimaryContainer, theme::hoverLayer * over + theme::pressLayer * b.ui.pressAmount(control));
    return stack(filled(stack(glyph("\U000F003B", state.cell * 0.46f, theme::onPrimaryContainer)), state.cell * (0.30f + 0.20f * over), fill))
        .padded(5).drawn([this, control](const Rect& r) { b.scene.hits.push_back({r, control}); });
}

// Its icon, over a dot for each window, or a bar when it has the focus.
Box DockView::app(const DockIcon& icon, bool held) {
    const Control control{ControlKind::DockItem, icon.key};
    const float hover = held ? 1.0f : b.ui.hoverAmount(control), press = b.ui.pressAmount(control);
    const float present = std::clamp(icon.present, 0.0f, 1.2f);
    const float size = state.cell * iconShare * (1 + 0.08f * hover - 0.08f * press) * present;
    const float down = icon.jump * 10 * (state.top ? 1.0f : -1.0f) - 3;
    alpha = clamp01(present);

    std::vector<Box> dots;
    const std::size_t count = icon.focused ? std::min<std::size_t>(1, icon.windows) : std::min<std::size_t>(3, icon.windows);
    const float dot = icon.focused ? 16 : 4;
    while (dots.size() < count) dots.push_back(filled(Box(), 2, icon.focused ? theme::primary : theme::onSurfaceVariant).wide(dot));
    const float wide = static_cast<float>(count) * (dot + 3) - 3;

    const float tint = ((icon.focused ? 0.10f : 0.0f) + theme::hoverLayer * hover + theme::pressLayer * press) * present;
    return stack(stack(sign(icon, size).wide(size).tall(size)).padded(down, 0, -down, 0),
                 when(count > 0, [&] { return column(space(), row(std::move(dots)).spaced(3).wide(wide).tall(4)).padded(0, 0, 1, 0); }))
        .drawn([this, control, tint, takes = !icon.leaving && !held](const Rect& r) {
            if (tint > 0.004f) shape(r, 14, faded(theme::onSurface, tint));
            if (takes) b.scene.hits.push_back({r, control});
        });
}

Box DockView::sign(const DockIcon& icon, float size) {
    if (icon.icon) return picture(icon.icon, 0);
    return filled(stack(words(initial(icon.name), text(theme::weightBold, theme::onSecondaryContainer, size * 0.5f), 1, false)), size * 0.28f, theme::secondaryContainer);
}

// ---- Over an app: its name, or its windows ----

Rect DockView::popup(float height) {
    if (!state.popup || state.popup->shown <= 0.01f) return {};
    const DockPopup& shown = *state.popup;
    const bool named = shown.cards.empty();
    const float radius = named ? 12 : 22;
    std::vector<Box> cards;
    for (const DockCard& window : shown.cards) cards.push_back(card(window, shown));
    Box all = named ? stack(words(shown.name, text(theme::weightText, theme::onSurface), 1, false)).tall(32) : row(std::move(cards)).padded(6);
    all = filled(std::move(all), radius, theme::surfaceContainerHigh);
    all.fit(height);

    alpha = clamp01(shown.shown);
    const Rect at{b.whole(shown.x), inwards(dock::depth + 6 - (1 - shown.shown) * 10, all.height(), height), shown.width(), all.height()};
    b.layer = &b.scene.top;
    shape({at.x - 1, at.y - 1, at.width + 2, at.height + 2}, radius + 1, faded(theme::outlineVariant, 0.8f * alpha));
    if (shown.open) b.scene.hits.push_back({at, {ControlKind::Panel}});
    all.place(at);
    b.layer = nullptr;
    return at;
}

// A window's title and the button that closes it, over a picture of it.
Box DockView::card(const DockCard& window, const DockPopup& shown) {
    const Control control{ControlKind::DockCard, window.address}, close{ControlKind::DockClose, window.address};
    const float onCross = b.ui.hoverAmount(close), over = std::max(b.ui.hoverAmount(control), onCross);
    const float tint = theme::hoverLayer * over + theme::pressLayer * b.ui.pressAmount(control);
    const auto takes = [this, open = shown.open](const Rect& r, const Control& what) {
        if (open) b.scene.hits.push_back({r, what});
    };
    Box cross = stack(glyph("\U000F0156", 14, theme::mix(theme::onSurfaceVariant, theme::onErrorContainer, onCross))).wide(24).tall(24).drawn([=, this](const Rect& r) {
        if (onCross > 0.01f) shape(r, 12, faded(theme::errorContainer, onCross * alpha));
        takes(r, close);
    });
    Box head = row(words(window.title, text(theme::weightText, theme::onSurface, theme::textSm)).grow(), std::move(cross)).spaced(2).padded(4, cardInside, 4, cardInside + 4).tall(38);
    return column(std::move(head), column(shot(window, shown).tall(dock::shotHeight)).padded(0, cardInside))
        .wide(dock::cardWidth).tall(dock::cardHeight).drawn([=, this](const Rect& r) {
            if (over > 0.01f) shape(r, 16, faded(theme::onSurface, tint * alpha));
            takes(r, control);
        });
}

Box DockView::shot(const DockCard& window, const DockPopup& shown) {
    if (!window.shot) return filled(stack(when(shown.icon != nullptr, [&] { return picture(shown.icon, 0).wide(52).tall(52); })), 10, theme::surfaceContainerHighest);
    const float tall = std::min(dock::shotWidth / window.aspect, dock::shotHeight);
    return stack(picture(window.shot, 8).wide(tall * window.aspect).tall(tall));
}

}  // namespace

DockScene layoutDock(float width, float height, const DockState& state, const Interaction& ui) {
    BarState around;
    around.atBottom = false;
    around.scale = state.scale;
    Builder b{around, ui, height, {}};
    DockView view(b, state);
    const Rect panel = view.panel(width, height), popup = view.popup(height);
    return {std::move(b.scene), panel, popup};
}
