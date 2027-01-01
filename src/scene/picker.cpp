// The colour picker's magnifier.
#include "builder.hpp"

using namespace drawing;

Scene layoutPicker(float width, float height, const PickerState& state, const Interaction& ui) {
    BarState dummy;
    Builder b{dummy, ui, height, {}};
    if (!state.shown || state.pixels.empty()) return std::move(b.scene);
    constexpr float lens = 168, pad = 8, foot = 40, away = 22;
    const float cardWidth = lens + 2 * pad, cardHeight = lens + pad + foot;
    // Beside the pointer, on whichever side there is room.
    float x = state.x + away, y = state.y + away;
    if (x + cardWidth > width - 4) x = state.x - away - cardWidth;
    if (y + cardHeight > height - 4) y = state.y - away - cardHeight;
    x = std::round(std::clamp(x, 4.0f, std::max(4.0f, width - cardWidth - 4)));
    y = std::round(std::clamp(y, 4.0f, std::max(4.0f, height - cardHeight - 4)));
    b.shapeOnScreen({x - 1, y - 1, cardWidth + 2, cardHeight + 2}, theme::shapeLg + 1, theme::outlineVariant);
    b.shapeOnScreen({x, y, cardWidth, cardHeight}, theme::shapeLg, theme::surface);
    const float left = x + pad, top = y + pad;
    const auto edge = [&](int i) { return std::round(lens * static_cast<float>(i) / static_cast<float>(state.across)); };
    for (int row = 0; row < state.across; ++row)
        for (int column = 0; column < state.across; ++column) {
            const auto i = static_cast<std::size_t>(row * state.across + column);
            b.shapeOnScreen({left + edge(column), top + edge(row), edge(column + 1) - edge(column), edge(row + 1) - edge(row)}, 0.0f,
                            state.pixels[i]);
        }
    // A dark and a light frame around the middle one: one of them shows on any colour.
    const int half = state.across / 2;
    const Rect middle{left + edge(half), top + edge(half), edge(half + 1) - edge(half), edge(half + 1) - edge(half)};
    const auto frame = [&](float out, theme::Color color) {
        const Rect r{middle.x - out, middle.y - out, middle.width + 2 * out, middle.height + 2 * out};
        b.shapeOnScreen({r.x, r.y, r.width, 1}, 0.0f, color);
        b.shapeOnScreen({r.x, r.y + r.height - 1, r.width, 1}, 0.0f, color);
        b.shapeOnScreen({r.x, r.y, 1, r.height}, 0.0f, color);
        b.shapeOnScreen({r.x + r.width - 1, r.y, 1, r.height}, 0.0f, color);
    };
    frame(1, {1, 1, 1, 1});
    frame(2, {0, 0, 0, 1});
    const float line = top + lens;
    b.shapeOnScreen({left + 2, line + 10, 20, 20}, 6, theme::outline);
    b.shapeOnScreen({left + 3, line + 11, 18, 18}, 5, state.pixels[state.pixels.size() / 2]);
    b.label({left + 30, line, lens - 30, foot}, state.code, text(theme::weightBold, theme::onSurface), 1.0f, true);
    return std::move(b.scene);
}
