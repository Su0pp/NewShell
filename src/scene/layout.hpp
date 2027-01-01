#pragma once

// Boxes in rows, columns and stacks, which find their own places.
//
// A surface used to be drawn by working out every rectangle by hand. What one thing took then had to be known by all that
// came after it, and once more by whoever asked how tall the whole would be. With boxes each one says how large it is and
// how it is drawn, once:
//
//     row(avatar().wide(42).tall(42), lines().grow(), button().wide(40).tall(40)).spaced(8).padded(14)
//
// fit() measures a tree of them, leaves out what there is no room for, and place() gives each its rectangle and draws it:
// a box first, then what is inside it.

#include <functional>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include "../renderer.hpp"

namespace drawing {

struct Box {
    enum class Way { Stack, Row, Column };
    // Where a box goes that is smaller than its place, across its row or column, or both ways in a stack.
    enum class Side { Start, Middle, End };
    using Draw = std::function<void(const Rect&)>;

    Way way = Way::Stack;
    std::vector<Box> inside;

    Box() = default;
    explicit Box(Draw how) : draw_(std::move(how)) {}

    // Its size. One that is not given comes from what is inside; across its row or column the box then fills its place.
    Box& wide(float width) & { width_ = width; return *this; }
    Box& tall(float height) & { height_ = height; return *this; }
    // Takes this share of the room its row or column has left. What it measures by itself does not count.
    Box& grow(float share = 1) & { grow_ = share; return *this; }
    Box& spaced(float gap) & { gap_ = gap; return *this; }
    Box& padded(float all) & { return padded(all, all, all, all); }
    Box& padded(float upright, float sideways) & { return padded(upright, sideways, upright, sideways); }
    Box& padded(float top, float right, float bottom, float left) & {
        top_ = top, right_ = right, bottom_ = bottom, left_ = left;
        return *this;
    }
    Box& side(Side side) & { side_ = side; return *this; }
    // Where there is no room for all, those with the lowest number go first. 0: it always stays.
    Box& leaves(int order) & { order_ = order; return *this; }
    // A row that leaves out those at its end which do not fit, instead of running over.
    Box& clipped() & { clipped_ = true; return *this; }
    // In a list: it belongs to the row after it, and is not shown as the last one.
    Box& leads() & { leads_ = true; return *this; }
    // Asked when its place is known: if the answer is no, neither it nor what is inside is drawn.
    Box& seen(std::function<bool(const Rect&)> ask) & { seen_ = std::move(ask); return *this; }
    // What is drawn under what is inside, and something to do once all of that is drawn.
    Box& drawn(Draw how) & { draw_ = std::move(how); return *this; }
    Box& then(std::function<void()> what) & { after_ = std::move(what); return *this; }

    // The same for a box that was just made, so that they can be strung together.
    Box&& wide(float width) && { return std::move(wide(width)); }
    Box&& tall(float height) && { return std::move(tall(height)); }
    Box&& grow(float share = 1) && { return std::move(grow(share)); }
    Box&& spaced(float gap) && { return std::move(spaced(gap)); }
    Box&& padded(float all) && { return std::move(padded(all)); }
    Box&& padded(float upright, float sideways) && { return std::move(padded(upright, sideways)); }
    Box&& padded(float top, float right, float bottom, float left) && { return std::move(padded(top, right, bottom, left)); }
    Box&& side(Side where) && { return std::move(side(where)); }
    Box&& leaves(int order) && { return std::move(leaves(order)); }
    Box&& clipped() && { return std::move(clipped()); }
    Box&& leads() && { return std::move(leads()); }
    Box&& seen(std::function<bool(const Rect&)> ask) && { return std::move(seen(std::move(ask))); }
    Box&& drawn(Draw how) && { return std::move(drawn(std::move(how))); }
    Box&& then(std::function<void()> what) && { return std::move(then(std::move(what))); }

    // Measures it all; with less height than that, boxes leave in their order until it fits or none is left that may.
    void fit(float height);
    // After fit(): what it measures.
    float width() const { return naturalWidth_; }
    float height() const { return naturalHeight_; }
    bool left() const { return gone_; }
    bool leading() const { return leads_; }

    // Draws it there. After fit().
    void place(const Rect& at) const;

private:
    void measure();
    int nextToLeave() const;
    void leave(int order);

    Draw draw_;
    std::function<void()> after_;
    std::function<bool(const Rect&)> seen_;
    std::optional<float> width_, height_;
    float grow_ = 0, gap_ = 0;
    float top_ = 0, right_ = 0, bottom_ = 0, left_ = 0;
    Side side_ = Side::Middle;
    int order_ = 0;
    bool clipped_ = false, leads_ = false, gone_ = false;
    float naturalWidth_ = 0, naturalHeight_ = 0;
};

// What goes into a box: another, one that may not be there, or a list of them.
inline void put(std::vector<Box>& inside, Box&& box) { inside.push_back(std::move(box)); }
inline void put(std::vector<Box>& inside, std::optional<Box>&& box) { if (box) inside.push_back(std::move(*box)); }
inline void put(std::vector<Box>& inside, std::vector<Box>&& boxes) {
    for (Box& box : boxes) inside.push_back(std::move(box));
}

template <typename... Boxes>
Box boxes(Box::Way way, Boxes&&... inside) {
    static_assert((!std::is_lvalue_reference_v<Boxes> && ...), "move it: a box is in one place only");
    Box box;
    box.way = way;
    box.inside.reserve(sizeof...(inside));
    (put(box.inside, std::forward<Boxes>(inside)), ...);
    return box;
}
template <typename... Boxes>
Box row(Boxes&&... inside) { return boxes(Box::Way::Row, std::forward<Boxes>(inside)...); }
template <typename... Boxes>
Box column(Boxes&&... inside) { return boxes(Box::Way::Column, std::forward<Boxes>(inside)...); }
// One over the other.
template <typename... Boxes>
Box stack(Boxes&&... inside) { return boxes(Box::Way::Stack, std::forward<Boxes>(inside)...); }

// Takes up what room is left.
inline Box space() { return Box().grow(); }

// Made only when it is wanted.
template <typename Make>
std::optional<Box> when(bool wanted, Make make) {
    if (!wanted) return std::nullopt;
    return make();
}

// A list that scrolls by whole rows. It is made when its height is known, shows its rows from `scrolled` on, and returns how
// many can be scrolled past: the last one that has everything after it in view. `least` is how many rows it shows even if they
// do not fit: none, or the first.
int placeList(std::vector<Box> rows, const Rect& area, float gap, int scrolled, int least = 1);

}  // namespace drawing
