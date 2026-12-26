#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <memory>
#include <vector>

// Puts pictures of something that scrolls together into one tall picture. Each new picture is found in what is there
// already by the rows of it that moved, so headers, sidebars and buttons that stay in place do not confuse it. It grows at
// both ends. Rows are counted from the top of the first picture, so those above it are below zero.
class Stitcher {
public:
    enum class Step {
        Still,  // nothing moved
        Grew,   // new rows were added, at either end
        Back,   // somewhere that is in the picture already
        Moving, // on its way, and seen between two pixels: nothing was added, the next pictures will tell
        Lost,   // it moved, but not to anywhere that can be recognised
        Full,   // no room for more
    };

    // Rows of RGBA, four bytes a pixel. Every picture has to be as wide as the first; one may be taller or lower.
    // The last one is taken as it is, even in the middle of a movement.
    Step add(const std::vector<unsigned char>& pixels, int width, int height, bool last = false);

    int width() const { return width_; }
    int height() const { return width_ > 0 ? bottom_ - top_ : 0; }
    // Where the top of the last picture that was recognised lies.
    int position() const { return position_; }
    // The tall picture; the stitcher is empty afterwards.
    std::vector<unsigned char> take();

private:
    using Marks = std::vector<std::uint8_t>;  // how bright each of `cells_` stretches of each row is
    // Rows that can be added to at both ends.
    struct Rows {
        std::vector<unsigned char> bytes;
        std::size_t row = 0;    // bytes in one
        std::size_t spare = 0;  // rows of room at the front
        void grow(int before, int after);
        unsigned char* at(int index) { return bytes.data() + (spare + static_cast<std::size_t>(index)) * row; }
        const unsigned char* at(int index) const { return bytes.data() + (spare + static_cast<std::size_t>(index)) * row; }
    };
    struct Picture {
        std::vector<unsigned char> pixels;
        int height = 0, position = 0;
        const unsigned char* row(int y, int width) const {
            return pixels.data() + static_cast<std::size_t>(y) * static_cast<std::size_t>(width) * 4;
        }
    };

    Marks marksOf(const unsigned char* pixels, int height) const;
    // Adds what a picture has that the tall one has not.
    void write(const std::shared_ptr<const Picture>& picture, const Marks& marks);
    // Which columns move with the page, from two pictures in a row.
    void watchColumns(const Picture& before, const Picture& now);
    void remember(const std::shared_ptr<const Picture>& picture);
    // Rows that were seen several times become what most of the pictures show, so that a scroll bar or a line that is lit
    // up under the pointer does not stay.
    void settle(int from, int to);
    // Columns that never moved, such as a sidebar, are drawn once instead of once for every picture.
    void drawFixedColumns();

    int width_ = 0, cells_ = 0;
    int position_ = 0;
    int lastHeight_ = 0;
    int passed_ = 0;   // pictures in a row that were left out as Moving
    int top_ = 0, bottom_ = 0;  // the rows there are
    int fixedTop_ = 0, fixedBottom_ = 0;  // rows of a picture that stayed as they were, whatever was scrolled
    int steps_ = 0;    // pictures after the first that were recognised somewhere else
    Rows pixels_, marks_;       // the tall picture
    std::deque<bool> settled_;  // of each row of it
    Marks last_;                // of the last picture that was recognised
    std::shared_ptr<const Picture> lastPicture_, first_, end_;  // the last, the topmost and the lowest
    std::vector<std::shared_ptr<const Picture>> seen_;          // some more, to settle rows with
    std::vector<int> movedEdges_, changes_;                     // of each column
};
