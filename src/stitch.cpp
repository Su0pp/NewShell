#include "stitch.hpp"

#include <algorithm>
#include <cstdlib>
#include <utility>

namespace {

constexpr int same = 2;       // brightness may differ by this much and still be the same
constexpr int edge = 4;       // a stretch says something when it differs this much from the row above
constexpr int mostRows = 32000;
constexpr std::size_t mostBytes = std::size_t{256} << 20;
constexpr std::size_t mostSeen = std::size_t{160} << 20;

int light(const unsigned char* p) { return (2 * p[0] + 5 * p[1] + p[2]) / 8; }
bool alike(const unsigned char* a, const unsigned char* b, int room) {
    return std::abs(a[0] - b[0]) <= room && std::abs(a[1] - b[1]) <= room && std::abs(a[2] - b[2]) <= room;
}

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

void Stitcher::Rows::grow(int before, int after) {
    const std::size_t front = static_cast<std::size_t>(before);
    if (front > spare) {
        // Room for more than is asked for, or every step up would move all of it.
        const std::size_t have = bytes.size() / row - spare, room = front + std::max<std::size_t>(have / 3, 600);
        std::vector<unsigned char> wider((room + have) * row);
        std::copy(bytes.begin() + static_cast<std::ptrdiff_t>(spare * row), bytes.end(), wider.begin() + static_cast<std::ptrdiff_t>(room * row));
        bytes = std::move(wider);
        spare = room;
    }
    spare -= front;
    bytes.resize(bytes.size() + static_cast<std::size_t>(after) * row);
}

void Stitcher::write(const std::shared_ptr<const Picture>& picture, const Marks& marks) {
    // New rows come together with those up to the middle of the picture. What sits at its end (a status bar, a floating
    // button) is written over by the next picture that way. After a long way there are fewer, but never those of a header
    // or a footer that stays.
    const int height = picture->height, position = picture->position;
    const int below = std::max(0, position + height - bottom_), above = std::max(0, top_ - position);
    if (below == 0 && above == 0) return;
    pixels_.grow(above, below);
    marks_.grow(above, below);
    settled_.insert(settled_.begin(), static_cast<std::size_t>(above), false);
    settled_.insert(settled_.end(), static_cast<std::size_t>(below), false);
    top_ -= above;
    bottom_ += below;
    const auto copy = [&](int from, int to) {
        for (int y = from; y < to; ++y) {
            const int index = position + y - top_;
            if (settled_[static_cast<std::size_t>(index)]) continue;
            std::copy_n(picture->row(y, width_), pixels_.row, pixels_.at(index));
            std::copy_n(marks.data() + static_cast<std::size_t>(y) * marks_.row, marks_.row, marks_.at(index));
        }
    };
    if (below > 0) {
        const int old = height - below;  // so many of its rows are there already
        const int from = std::min(std::max(old / 2, fixedTop_), std::max(0, old - fixedBottom_));
        copy(std::max(from, std::min(fixedTop_, old)), height);
        end_ = picture;
    }
    if (above > 0) {
        const int to = std::max((height + above) / 2, std::min(above + fixedTop_, height));
        copy(0, std::max(above, std::min(to, height - fixedBottom_)));
        first_ = picture;
    }
}

void Stitcher::watchColumns(const Picture& before, const Picture& now) {
    std::vector<int> open;
    for (int x = 0; x < width_; ++x)
        if (movedEdges_[static_cast<std::size_t>(x)] == 0) open.push_back(x);
    const int distance = now.position - before.position, both = std::min(before.height, now.height);
    for (int y = 1; y < both; ++y) {
        const unsigned char *here = now.row(y, width_), *over = now.row(y - 1, width_);
        const unsigned char *was = before.row(y, width_), *wasOver = before.row(y - 1, width_);
        const int from = y + distance;  // where this row was in the picture before
        const bool known = from >= 2 && from < before.height - 1;
        for (const int x : open) {
            const std::size_t i = static_cast<std::size_t>(x) * 4;
            if (alike(here + i, was + i, 3)) continue;
            ++changes_[static_cast<std::size_t>(x)];
            const int value = light(here + i), step = value - light(over + i);
            if (std::abs(step) < 6 || std::abs(step - (light(was + i) - light(wasOver + i))) < 4) continue;
            // An edge that was not here before. It moved with the page when it was `distance` further on, or when that
            // cannot be told.
            if (!known) {
                ++movedEdges_[static_cast<std::size_t>(x)];
                continue;
            }
            const unsigned char* old = before.row(from, width_) + i;
            const std::size_t row = static_cast<std::size_t>(width_) * 4;
            const int a = light(old - 2 * row), b = light(old - row), c = light(old), d = light(old + row);
            const int low = std::min({b, c, d}), high = std::max({a, b, c, d}), room = 3 + (high - std::min(low, a)) / 4;
            if (value >= low - room && value <= std::max({b, c, d}) + room && high - std::min(low, a) >= std::abs(step) * 2 / 3)
                ++movedEdges_[static_cast<std::size_t>(x)];
        }
    }
}

void Stitcher::remember(const std::shared_ptr<const Picture>& picture) {
    const std::size_t size = std::max<std::size_t>(picture->pixels.size(), 1);
    const std::size_t most = std::clamp<std::size_t>(mostSeen / size, 3, 8);
    const int apart = picture->height / static_cast<int>(most - 1);
    for (const auto& one : seen_)
        if (std::abs(one->position - picture->position) < apart) return;
    if (seen_.size() >= most) {
        // The one furthest away goes. No other picture will show the rows it has, so they are settled first.
        const auto furthest = std::max_element(seen_.begin(), seen_.end(), [&](const auto& a, const auto& b) {
            return std::abs(a->position - picture->position) < std::abs(b->position - picture->position);
        });
        settle((*furthest)->position, (*furthest)->position + (*furthest)->height);
        seen_.erase(furthest);
    }
    seen_.push_back(picture);
}

void Stitcher::settle(int from, int to) {
    struct View {
        const unsigned char* row;
        int off;  // from the middle of its picture
    };
    std::vector<View> views;
    const std::size_t bytes = pixels_.row;
    for (int at = std::max(from, top_); at < std::min(to, bottom_); ++at) {
        const std::size_t index = static_cast<std::size_t>(at - top_);
        if (settled_[index]) continue;
        views.clear();
        for (const auto& one : seen_) {
            const int y = at - one->position;
            if (y >= fixedTop_ && y < one->height - fixedBottom_) views.push_back({one->row(y, width_), std::abs(2 * y - one->height)});
        }
        if (views.size() < 3) continue;  // two say nothing about which is right
        settled_[index] = true;
        std::sort(views.begin(), views.end(), [](const View& a, const View& b) { return a.off < b.off; });
        unsigned char* out = pixels_.at(at - top_);
        if (std::all_of(views.begin() + 1, views.end(), [&](const View& v) { return std::equal(v.row, v.row + bytes, views[0].row); })) {
            std::copy_n(views[0].row, bytes, out);
            continue;
        }
        for (std::size_t i = 0; i < bytes; i += 4) {
            std::size_t best = 0;
            int most = 0;
            for (std::size_t v = 0; v < views.size(); ++v) {
                int votes = 0;
                for (const View& other : views) votes += alike(views[v].row + i, other.row + i, 6) ? 1 : 0;
                // Among equals the one nearest to the middle.
                if (votes > most) {
                    most = votes;
                    best = v;
                }
                if (votes * 2 > static_cast<int>(views.size())) break;
            }
            std::copy_n(views[best].row + i, 4, out + i);
        }
    }
}

void Stitcher::drawFixedColumns() {
    if (steps_ == 0 || !first_ || !end_ || first_ == end_) return;
    const Picture &first = *first_, &end = *end_;
    const int both = std::min(first.height, end.height);
    if (first.position != top_ || end.position + end.height != bottom_ || bottom_ - top_ <= both) return;
    // Any sign of moving is enough, also right beside it when it changed itself: a page may have only a word or two here.
    const auto fixed = [&](int x) {
        if (movedEdges_[static_cast<std::size_t>(x)] > 0) return false;
        const int changes = changes_[static_cast<std::size_t>(x)];
        if (changes == 0) return true;
        for (int near = std::max(0, x - 12); near <= std::min(width_ - 1, x + 12); ++near)
            if (movedEdges_[static_cast<std::size_t>(near)] > 0) return false;
        return changes * 4 < both;
    };
    for (int x = 0; x < width_;) {
        if (!fixed(x)) {
            ++x;
            continue;
        }
        int until = x;
        while (until < width_ && fixed(until)) ++until;
        // The widest stretch of rows with nothing in them. There it can be pulled apart.
        int split = -1, widest = 7;
        for (int y = std::max(1, both / 10), start = y; y < both; ++y) {
            const unsigned char *here = first.row(y, width_), *over = first.row(y - 1, width_), *other = end.row(y, width_);
            bool plain = true;
            for (int c = x; c < until && plain; ++c) {
                const std::size_t i = static_cast<std::size_t>(c) * 4;
                plain = alike(here + i, over + i, 2) && alike(here + i, other + i, 4);
            }
            if (!plain) start = y + 1;
            else if (y - start + 1 > widest) {
                widest = y - start + 1;
                split = start + widest / 2;
            }
        }
        if (split >= 0) {
            for (int c = x; c < until; ++c) {
                const std::size_t i = static_cast<std::size_t>(c) * 4;
                // Something came into it that would be left out: then it is not as fixed as it looked.
                int differ = 0;
                for (int y = 0; y < split && differ < 4; ++y) differ += alike(first.row(y, width_) + i, end.row(y, width_) + i, 6) ? 0 : 1;
                if (differ >= 4) continue;
                const int rows = bottom_ - top_, tail = rows - (end.height - split);
                for (int y = 0; y < rows; ++y) {
                    const unsigned char* from = y < split ? first.row(y, width_) : y < tail ? first.row(split, width_) : end.row(y - rows + end.height, width_);
                    std::copy_n(from + i, 4, pixels_.at(y) + i);
                }
            }
        }
        x = until;
    }
}

Stitcher::Step Stitcher::add(const std::vector<unsigned char>& pixels, int width, int height, bool last) {
    if (width <= 0 || height <= 0 || pixels.size() < static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4)
        return Step::Lost;
    const std::size_t size = static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4;
    const auto keep = [&](int position) {
        auto picture = std::make_shared<Picture>();
        picture->pixels.assign(pixels.begin(), pixels.begin() + static_cast<std::ptrdiff_t>(size));
        picture->height = height;
        picture->position = position;
        return std::shared_ptr<const Picture>(std::move(picture));
    };
    if (width_ == 0) {
        width_ = width;
        cells_ = std::clamp(width / 20, 1, 96);
        last_ = marksOf(pixels.data(), height);
        pixels_.row = static_cast<std::size_t>(width) * 4;
        marks_.row = static_cast<std::size_t>(cells_);
        fixedTop_ = fixedBottom_ = 0;
        movedEdges_.assign(static_cast<std::size_t>(width), 0);
        changes_.assign(static_cast<std::size_t>(width), 0);
        lastPicture_ = first_ = end_ = keep(0);
        write(lastPicture_, last_);
        remember(lastPicture_);
        lastHeight_ = height;
        return Step::Grew;
    }
    if (width != width_) return Step::Lost;
    Marks now = marksOf(pixels.data(), height);
    const auto there = [&](int y, int c) { return static_cast<int>(marks_.at(y - top_)[c]); };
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
        if (position_ + height > bottom_) write(keep(position_), now);  // taller than the last, it has more to show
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
    const int furthest = std::max(1, height * 9 / 10);
    // How much of what moved is found at each distance, and the best of them.
    std::vector<float> likeness(static_cast<std::size_t>(2 * furthest + 1), 0.0f);
    float best = 0;
    int bestAt = 0;
    bool found = false, exact = false;
    // A header at the start of the tall picture and a footer at its end hide what the page has there.
    const int from = top_ + 1 + std::min(fixedTop_, height / 4), until = bottom_ - 1 - std::min(fixedBottom_, height / 4);
    const auto attempt = [&](int distance, bool far) {
        if (distance == 0) return;
        const int position = position_ + distance;
        int points = 0, tried = 0, apart = 0, row = -1;  // `apart`: how many different rows had something to compare
        bool hopeless = false;
        for (const Cell& cell : moved) {
            const int y = position + cell.row;
            if (y < from || y >= until) continue;
            if (cell.row != row) ++apart;
            row = cell.row;
            if (++tried == 120 && points < 36) {
                hopeless = true;
                break;
            }
            const int here = there(y, cell.column);
            if (std::abs(here - cell.value) <= same) {
                points += 2;
                continue;
            }
            // Between two rows, when the page moved by part of a pixel.
            const int above = there(y - 1, cell.column), below = there(y + 1, cell.column);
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
        if ((changed * 4 < telling && like < 0.8f) || (changed * 2 < telling && like < 0.5f)) found = false;
    }
    if (!found && changed * 4 >= telling) {
        // Perhaps back to somewhere further away that is in the picture already.
        best = 0;
        for (int position = top_; position <= bottom_ - height; ++position)
            if (std::abs(position - position_) > furthest) attempt(position - position_, true);
    }
    if (!found) {
        // A film or a blinking cursor in a page that stands still changes a part of it only.
        return changed * 5 < telling * 2 ? still(Step::Still) : Step::Lost;
    }
    // Between two pixels a seam could be a row off. A page that glides is at rest soon, and as long as it has not gone
    // far there is no hurry.
    if (!exact && !last && passed_ < 3 && std::abs(bestAt - position_) * 5 < height) {
        ++passed_;
        return Step::Moving;
    }
    passed_ = 0;
    const int rows = std::max(bottom_, bestAt + height) - std::min(top_, bestAt);
    if (rows > mostRows || static_cast<std::size_t>(rows) * static_cast<std::size_t>(width_) * 4 > mostBytes) return Step::Full;
    position_ = bestAt;
    const bool grows = rows > bottom_ - top_;
    const auto stays = [&](int y) {
        const auto row = static_cast<std::ptrdiff_t>(y) * cells_;
        return std::equal(now.begin() + row, now.begin() + row + cells_, last_.begin() + row, [](int a, int b) { return std::abs(a - b) <= same; });
    };
    int fixedTop = 0, fixedBottom = 0;
    while (fixedTop < both && stays(fixedTop)) ++fixedTop;
    if (height == lastHeight_)
        while (fixedBottom < both - fixedTop && stays(both - 1 - fixedBottom)) ++fixedBottom;
    // Empty rows look as if they stayed too, but not in every step.
    fixedTop_ = steps_ == 0 ? fixedTop : std::min(fixedTop_, fixedTop);
    if (height == lastHeight_) fixedBottom_ = steps_ == 0 ? fixedBottom : std::min(fixedBottom_, fixedBottom);
    ++steps_;
    const std::shared_ptr<const Picture> picture = keep(position_);
    watchColumns(*lastPicture_, *picture);
    write(picture, now);
    remember(picture);
    lastPicture_ = picture;
    last_ = std::move(now);
    lastHeight_ = height;
    return grows ? Step::Grew : Step::Back;
}

std::vector<unsigned char> Stitcher::take() {
    if (width_ > 0) {
        settle(top_, bottom_);
        drawFixedColumns();
        pixels_.bytes.erase(pixels_.bytes.begin(), pixels_.bytes.begin() + static_cast<std::ptrdiff_t>(pixels_.spare * pixels_.row));
    }
    std::vector<unsigned char> out = std::move(pixels_.bytes);
    *this = Stitcher{};
    return out;
}
