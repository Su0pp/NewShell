#include "widgets.hpp"

namespace drawing {

void Widgets::shape(const Rect& r, const Radii& radii, theme::Color color) { b.shapeOnScreen(r, radii, color); }

void Widgets::label(const Rect& r, const std::string& content, const TextStyle& style, float strength, bool left) {
    b.label(r, content, style, strength, left);
}

void Widgets::button(const Control& control, const Rect& r, const Radii& radii, theme::Color color, theme::Color content, float strength) {
    if (strength > 0.5f) b.buttonOnScreen(control, r, radii, faded(color, strength), content);
    else shape(r, radii, faded(color, strength));
}

Box Widgets::words(std::string content, const TextStyle& style, float strength, bool left) {
    return Box([this, content = std::move(content), style, strength, left](const Rect& r) { label(r, content, style, alpha * strength, left); });
}

Box Widgets::glyph(const std::string& icon, float size, theme::Color color, float strength) {
    return words(icon, iconSized(color, size), strength, false);
}

Box Widgets::filled(Box box, float radius, theme::Color color) {
    box.drawn([this, radius, color](const Rect& r) { shape(r, radius, faded(color, alpha)); });
    return box;
}

Box Widgets::pressed(Box box, const Control& control, float resting, theme::Color color, theme::Color ink, bool enabled, float squeezed) {
    const float radius = b.pressedRadius(control, resting, squeezed);
    box.drawn([this, control, radius, color, ink, enabled](const Rect& r) {
        if (enabled) button(control, r, radius, color, ink, alpha);
        else shape(r, radius, faded(color, alpha));
    });
    return box;
}

Box Widgets::roundButton(const Control& control, float size, const char* icon, float iconSize, theme::Color color, theme::Color ink, bool enabled,
                         std::optional<float> resting, float squeezed) {
    return pressed(stack(glyph(icon, iconSize, ink, enabled ? 1 : 0.38f)), control, resting.value_or(size / 2), color, ink, enabled, squeezed).wide(size).tall(size);
}

Box Widgets::chip(const Control& control, const std::string& content, float width, float height, theme::Color color, theme::Color ink, int weight, float size) {
    return pressed(stack(words(content, text(weight, ink, size), 1, false)), control, height / 2, color, ink).wide(width).tall(height);
}

Box Widgets::entry(Box icon, float iconGap, Box name, Box detail, float top, float between, std::optional<Box> right, float rightGap) {
    Box lines = column(std::move(name).tall(20), std::move(detail)).spaced(between).padded(top, 0, 0, 0).grow();
    if (right) lines = row(std::move(lines), std::move(*right)).spaced(rightGap).grow();
    return row(std::move(icon), std::move(lines)).spaced(iconGap);
}

Box Widgets::picture(std::shared_ptr<const Image> image, float radius) {
    return Box([this, image = std::move(image), radius](const Rect& r) {
        (b.layer ? b.layer->pictures : b.scene.pictures).push_back({r, radius, image, alpha});
    });
}

Box Widgets::level(float share, float height, theme::Color color) {
    return Box([this, share, height, color](const Rect& r) {
        shape(r, height / 2, faded(theme::surfaceContainerHighest, alpha));
        shape({r.x, r.y, std::max(r.height, r.width * clamp01(share)), r.height}, height / 2, faded(color, alpha));
    }).tall(height);
}

}  // namespace drawing
