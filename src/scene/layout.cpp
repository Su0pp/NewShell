#include "layout.hpp"

#include <algorithm>

namespace drawing {

void Box::measure() {
    float along = 0, across = 0, wide = 0, tall = 0;
    bool first = true;
    for (Box& box : inside) {
        if (box.gone_) continue;
        box.measure();
        wide = std::max(wide, box.naturalWidth_);
        tall = std::max(tall, box.naturalHeight_);
        if (way == Way::Stack) continue;
        const bool sideways = way == Way::Row;
        // One that grows needs only what it was told to.
        const std::optional<float>& told = sideways ? box.width_ : box.height_;
        const float own = sideways ? box.naturalWidth_ : box.naturalHeight_;
        along += (box.grow_ > 0 ? told.value_or(0) : own) + (first ? 0 : gap_);
        across = std::max(across, sideways ? box.naturalHeight_ : box.naturalWidth_);
        first = false;
    }
    if (way == Way::Row) wide = along, tall = across;
    if (way == Way::Column) wide = across, tall = along;
    naturalWidth_ = width_.value_or(wide + left_ + right_);
    naturalHeight_ = height_.value_or(tall + top_ + bottom_);
}

int Box::nextToLeave() const {
    int next = 0;
    for (const Box& box : inside) {
        if (box.gone_) continue;
        for (const int order : {box.order_, box.nextToLeave()})
            if (order > 0 && (next == 0 || order < next)) next = order;
    }
    return next;
}

void Box::leave(int order) {
    for (Box& box : inside) {
        if (box.order_ == order) box.gone_ = true;
        else box.leave(order);
    }
}

void Box::fit(float height) {
    measure();
    while (naturalHeight_ > height) {
        const int order = nextToLeave();
        if (order == 0) return;
        leave(order);
        measure();
    }
}

void Box::place(const Rect& at) const {
    if (gone_ || (seen_ && !seen_(at))) return;
    if (draw_) draw_(at);
    const Rect room{at.x + left_, at.y + top_, std::max(0.0f, at.width - left_ - right_), std::max(0.0f, at.height - top_ - bottom_)};
    // Across, a box without a size of its own fills its place.
    const auto across = [](const Box& box, const std::optional<float>& told, float from, float size) {
        const float own = told.value_or(size);
        const float spare = size - own;
        const float before = box.side_ == Side::Start ? 0 : box.side_ == Side::End ? spare : spare / 2;
        return std::pair{from + before, own};
    };
    if (way == Way::Stack) {
        for (const Box& box : inside) {
            const auto [x, width] = across(box, box.width_, room.x, room.width);
            const auto [y, height] = across(box, box.height_, room.y, room.height);
            box.place({x, y, width, height});
        }
        if (after_) after_();
        return;
    }
    const bool sideways = way == Way::Row;
    const float length = sideways ? room.width : room.height;
    float taken = 0, shares = 0;
    int count = 0;
    const auto basis = [&](const Box& box) {
        if (box.grow_ > 0) return (sideways ? box.width_ : box.height_).value_or(0);
        return sideways ? box.naturalWidth_ : box.naturalHeight_;
    };
    for (const Box& box : inside) {
        if (box.gone_) continue;
        taken += basis(box);
        shares += box.grow_;
        ++count;
    }
    const float spare = std::max(0.0f, length - taken - gap_ * static_cast<float>(std::max(0, count - 1)));
    float at_ = sideways ? room.x : room.y;
    const float end = at_ + length;
    for (const Box& box : inside) {
        if (box.gone_) continue;
        const float size = basis(box) + (box.grow_ > 0 ? spare * box.grow_ / shares : 0);
        if (clipped_ && at_ + size > end + 0.01f) break;
        if (sideways) {
            const auto [y, height] = across(box, box.height_, room.y, room.height);
            box.place({at_, y, size, height});
        } else {
            const auto [x, width] = across(box, box.width_, room.x, room.width);
            box.place({x, at_, width, size});
        }
        at_ += size + gap_;
    }
    if (after_) after_();
}

int placeList(std::vector<Box> rows, const Rect& area, float gap, int scrolled, int least) {
    if (rows.empty()) return 0;
    for (Box& box : rows) box.fit(area.height);
    const int count = static_cast<int>(rows.size());
    int last = count - 1;
    for (float used = 0; last >= 0; --last) {
        used += rows[static_cast<std::size_t>(last)].height() + (used > 0 ? gap : 0);
        if (used > area.height) break;
    }
    last = std::clamp(last + 1, 0, count - 1);
    const int first = std::clamp(scrolled, 0, last);
    float y = area.y;
    for (int i = first; i < count; ++i) {
        const Box& box = rows[static_cast<std::size_t>(i)];
        const auto fits = [&](float bottom) { return bottom - area.y <= area.height + 0.01f; };
        if (i >= first + least && !fits(y + box.height())) break;
        if (box.leading() && i + 1 < count && !fits(y + box.height() + gap + rows[static_cast<std::size_t>(i) + 1].height())) break;
        box.place({area.x, y, area.width, box.height()});
        y += box.height() + gap;
    }
    return last;
}

}  // namespace drawing
