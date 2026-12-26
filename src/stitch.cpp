#include "stitch.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {

constexpr int same = 2;       // brightness may differ by this much and still be the same
constexpr int edge = 4;       // a stretch says something when it differs this much from the row above
constexpr int mostRows = 32000;
constexpr std::size_t mostBytes = std::size_t{256} << 20;

struct Cell {
    int row, column, value;
};

}  // namespace

Stitcher::Marks Stitcher::marksOf(const unsigned char* pixels, int height) const {
    Marks marks(static_cast<std::size_t>(height) * static_cast<std::size_t>(cells_));
    std::uint8_t* out = marks.data();
    for (int y = 0; y < height; ++y) {
        const unsigned char* p = pixels + static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) * 4;
        for (int c = 0; c < cells_; ++c) {
            const int from = width_ * c / cells_, to = width_ * (c + 1) / cells_;
            unsigned sum = 0;
            for (int x = from; x < to; ++x, p += 4) sum += 2u * p[0] + 5u * p[1] + p[2];
            *out++ = static_cast<std::uint8_t>(sum / (8u * static_cast<unsigned>(to - from)));
        }
    }
    return marks;
}

void Stitcher::write(const std::vector<unsigned char>& pixels, const Marks& marks, int height, int position, int fixedTop) {
    // The new rows come from the middle of the picture downwards. What sits at its bottom (a status bar, a floating
    // button) is written over by the next picture. After a long way they start higher, but not in a header that stays.
    const int added = position + height - this->height();
    if (added <= 0) return;
    const int from = std::max(0, std::min(std::max((height - added) / 2, fixedTop), height - added));
    const std::size_t row = static_cast<std::size_t>(width_) * 4, cells = static_cast<std::size_t>(cells_);
    const std::size_t to = static_cast<std::size_t>(position + from), end = static_cast<std::size_t>(position + height);
    pixels_.resize(end * row);
    marks_.resize(end * cells);
    std::copy(pixels.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(from) * row),
              pixels.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(height) * row),
              pixels_.begin() + static_cast<std::ptrdiff_t>(to * row));
    std::copy(marks.begin() + static_cast<std::ptrdiff_t>(static_cast<std::size_t>(from) * cells), marks.end(),
              marks_.begin() + static_cast<std::ptrdiff_t>(to * cells));
}

Stitcher::Step Stitcher::add(const std::vector<unsigned char>& pixels, int width, int height, bool last) {
    if (width <= 0 || height <= 0 || pixels.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4)
        return Step::Lost;
    if (width_ == 0) {
        width_ = width;
        cells_ = std::clamp(width / 20, 1, 96);
        last_ = marks_ = marksOf(pixels.data(), height);
        pixels_.assign(pixels.begin(), pixels.begin() + static_cast<std::ptrdiff_t>(marks_.size() / static_cast<std::size_t>(cells_) * static_cast<std::size_t>(width) * 4));
        lastHeight_ = height;
        return Step::Down;
    }
    if (width != width_) return Step::Lost;
    Marks now = marksOf(pixels.data(), height);
    const auto at = [&](const Marks& marks, int y, int c) {
        return static_cast<int>(marks[static_cast<std::size_t>(y) * static_cast<std::size_t>(cells_) + static_cast<std::size_t>(c)]);
    };

    // What changed since the last picture, and says something: the edges of letters, lines and pictures.
    std::vector<Cell> moved;
    std::size_t telling = 0, changed = 0;
    const int both = std::min(height, lastHeight_);
    for (int y = 1; y < both; ++y) {
        for (int c = 0; c < cells_; ++c) {
            const int value = at(now, y, c), was = at(last_, y, c);
            const bool tells = std::abs(value - at(now, y - 1, c)) >= edge;
            const bool told = std::abs(was - at(last_, y - 1, c)) >= edge;
            if (tells || told) ++telling;
            if (std::abs(value - was) <= same) continue;
            if (tells || told) ++changed;
            // A line across the page is one thing, not as many as it is wide: lines repeat, and would outvote the words.
            const bool more = c > 0 && std::abs(value - at(now, y, c - 1)) <= same && std::abs(at(now, y - 1, c) - at(now, y - 1, c - 1)) <= same;
            if (tells && !more) moved.push_back({y, c, value});
        }
    }
    const auto still = [&](Step step) {
        passed_ = 0;
        write(pixels, now, height, position_, 0);  // one that is taller than the last has more to show
        return step;
    };
    if (changed < 12 || changed * 50 < telling) return still(Step::Still);

    // Enough of them to try every distance, in an order that jumps about, so that the first few already say whether a
    // distance is worth more time.
    std::vector<Cell> some;
    const std::size_t enough = std::min<std::size_t>(moved.size(), 4000);
    some.reserve(enough);
    constexpr std::size_t groups = 61;
    for (std::size_t group = 0; group < groups; ++group)
        for (std::size_t i = group; i < enough; i += groups) some.push_back(moved[i * moved.size() / enough]);
    moved = std::move(some);
    const int rows = this->height();
    const int furthest = std::max(1, height * 9 / 10);
    // How much of what moved is found at each distance, and the best of them.
    std::vector<float> likeness(static_cast<std::size_t>(2 * furthest + 1), 0.0f);
    float best = 0;
    int bestAt = 0;
    bool found = false, exact = false;
    const auto attempt = [&](int distance, bool far) {
        if (distance == 0) return;
        const int position = position_ + distance;
        int points = 0, tried = 0, apart = 0, row = -1;  // `apart`: how many different rows had something to compare
        bool hopeless = false;
        for (const Cell& cell : moved) {
            const int y = position + cell.row;
            if (y < 1 || y >= rows - 1) continue;
            if (cell.row != row) ++apart;
            row = cell.row;
            if (++tried == 120 && points < 36) {
                hopeless = true;
                break;
            }
            const int here = at(marks_, y, cell.column);
            if (std::abs(here - cell.value) <= same) {
                points += 2;
                continue;
            }
            // Between two rows, when the page moved by part of a pixel.
            const int above = at(marks_, y - 1, cell.column), below = at(marks_, y + 1, cell.column);
            const int low = std::min({above, here, below}), high = std::max({above, here, below});
            const int room = same + (high - low) / 3;
            if (cell.value >= low - room && cell.value <= high + room) ++points;
        }
        if (tried == 0) return;
        const float like = static_cast<float>(points) / static_cast<float>(2 * tried);
        // When there is little to go by, nearly all of it has to be there.
        const bool little = tried * 12 < static_cast<int>(moved.size());
        if (far) {
            if (hopeless || little || tried < 40 || like < 0.82f || like <= best) return;
            best = like;
            bestAt = position;
            found = true;
            return;
        }
        if (hopeless || tried < 12 || like < (little ? 0.9f : 0.3f) || (little && (tried < 30 || apart < 8))) {
            if (!little) likeness[static_cast<std::size_t>(distance + furthest)] = like;
            return;
        }
        likeness[static_cast<std::size_t>(distance + furthest)] = like;
        // In a table whose rows all look alike the shortest way is the likeliest.
        const float value = like + 1 - 0.05f * static_cast<float>(std::abs(distance)) / static_cast<float>(height);
        if (value > best) {
            best = value;
            bestAt = position;
            found = true;
        }
    };
    for (int distance = -furthest; distance <= furthest; ++distance) attempt(distance, false);
    if (found) {
        // Nearly all of it is enough, wherever else it could be (a table whose rows are the same). Less will do when no
        // other place comes near it, as with a film playing in the page, and a bit less apart when it is close by.
        const float like = likeness[static_cast<std::size_t>(bestAt - position_ + furthest)];
        exact = like >= 0.95f;
        float second = 0;
        for (int distance = -furthest; distance <= furthest; ++distance)
            if (std::abs(position_ + distance - bestAt) > 3) second = std::max(second, likeness[static_cast<std::size_t>(distance + furthest)]);
        found = like >= 0.95f || like >= 1.2f * second ||
                (like >= 0.65f && like >= 1.05f * second && std::abs(bestAt - position_) * 2 <= height);
        // A tooltip that goes away is not a page that moves.
        if (changed * 4 < telling && like < 0.8f) found = false;
    }
    if (!found && changed * 4 >= telling) {
        // Perhaps back to somewhere further away that is in the picture already.
        best = 0;
        for (int position = 0; position <= rows - height; ++position)
            if (std::abs(position - position_) > furthest) attempt(position - position_, true);
    }
    if (!found) {
        // A film or a blinking cursor in a page that stands still changes a part of it only.
        return changed * 4 < telling ? still(Step::Still) : Step::Lost;
    }
    // Between two pixels a seam could be a row off. A page that glides is at rest soon, and as long as it has not gone
    // far there is no hurry.
    if (!exact && !last && passed_ < 3 && std::abs(bestAt - position_) * 5 < height) {
        ++passed_;
        return Step::Moving;
    }
    passed_ = 0;
    const int end = bestAt + height;
    if (end > mostRows || static_cast<std::size_t>(std::max(end, 0)) * static_cast<std::size_t>(width_) * 4 > mostBytes) return Step::Full;
    position_ = bestAt;
    const bool grows = end > rows;
    int fixedTop = 0;
    while (fixedTop < both && std::equal(now.begin() + fixedTop * cells_, now.begin() + (fixedTop + 1) * cells_, last_.begin() + fixedTop * cells_,
                                         [](int a, int b) { return std::abs(a - b) <= same; }))
        ++fixedTop;
    write(pixels, now, height, position_, fixedTop);
    last_ = std::move(now);
    lastHeight_ = height;
    return grows ? Step::Down : Step::Back;
}

std::vector<unsigned char> Stitcher::take() {
    marks_.clear();
    last_.clear();
    width_ = cells_ = position_ = lastHeight_ = passed_ = 0;
    return std::exchange(pixels_, {});
}
