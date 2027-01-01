#pragma once

// What the control centre, the notifications and the bar's popups are made of.

#include "builder.hpp"
#include "layout.hpp"

namespace drawing {

struct Widgets {
    Builder& b;
    // How much of what is being drawn shows: a page that is changing, or a card the panel has not grown over yet.
    float alpha = 1;

    explicit Widgets(Builder& builder) : b(builder) {}

    void shape(const Rect& r, const Radii& radii, theme::Color color);
    void label(const Rect& r, const std::string& content, const TextStyle& style, float strength, bool left = false);
    // A button; it takes input only once it is mostly there.
    void button(const Control& control, const Rect& r, const Radii& radii, theme::Color color, theme::Color content, float strength);

    // A line of text, and an icon in the middle of its place. `strength` is out of `alpha`.
    Box words(std::string content, const TextStyle& style, float strength = 1, bool left = true);
    Box glyph(const std::string& icon, float size, theme::Color color, float strength = 1);
    Box picture(std::shared_ptr<const Image> image, float radius);
    // A shape under what is in the box.
    Box filled(Box box, float radius, theme::Color color);
    // The same, as something to click. `resting` is its radius while it is not pressed, `squeezed` while it is.
    Box pressed(Box box, const Control& control, float resting, theme::Color color, theme::Color ink, bool enabled = true, float squeezed = theme::shapeSm);
    // A round button with an icon, and one with words.
    Box roundButton(const Control& control, float size, const char* icon, float iconSize, theme::Color color, theme::Color ink, bool enabled = true,
                    std::optional<float> resting = {}, float squeezed = theme::shapeSm);
    Box chip(const Control& control, const std::string& content, float width, float height, theme::Color color, theme::Color ink, int weight,
             float size = theme::textSm);
    // An icon, a name over a line of detail, and what stands at the right.
    Box entry(Box icon, float iconGap, Box name, Box detail, float top, float between, std::optional<Box> right, float rightGap);
    // A bar that is filled by a share.
    Box level(float share, float height, theme::Color color);
};

}  // namespace drawing
