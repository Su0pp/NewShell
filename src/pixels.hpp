#pragma once

#include <cmath>

#include "rect.hpp"

// Where things land on the screen's real pixels. Everything starts on a whole one, so edges and glyphs stay sharp.
namespace pixels {

// The nearest whole number, halves up. At a scale of 1.5 much lies on exactly half a pixel, where what floats leave over
// would send it to one side or the other; that little is given to the upper one.
inline float nearest(float value) { return std::floor(value + 0.501f); }

// The nearest place that is a whole real pixel, still in logical ones. What slides with things on it goes there first:
// then all of it takes each step together, and no button is a pixel wider on one frame than on the next.
inline float whole(float at, float scale) { return nearest(at * scale) / scale; }

// Both edges on a whole pixel, so neighbours that share an edge still do.
inline Rect snapped(const Rect& rect, float scaleX, float scaleY) {
    const float left = nearest(rect.x * scaleX), top = nearest(rect.y * scaleY);
    return {left, top, nearest((rect.x + rect.width) * scaleX) - left, nearest((rect.y + rect.height) * scaleY) - top};
}

// Where a glyph's picture starts, along one axis, for its anchor to be in the middle of a box. The box is put on a whole
// pixel first, as shapes are, and the glyph at a fixed distance from it: rounded by itself it would step to the next
// pixel at another moment than the button under it, and shake while both slide.
inline float centred(float start, float size, float scale, float anchor) {
    return nearest(start * scale) + nearest(size / 2 * scale - anchor);
}

// And for its text to begin at the box's start.
inline float leading(float start, float scale, float anchor) { return nearest(start * scale) + nearest(-anchor); }

}  // namespace pixels
