#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

// Puts pictures of something that scrolls together into one tall picture. Each new picture is found in what is there
// already by the rows of it that moved, so headers, sidebars and buttons that stay in place do not confuse it.
class Stitcher {
public:
    enum class Step {
        Still,  // nothing moved
        Down,   // new rows were added
        Back,   // somewhere that is in the picture already
        Moving, // on its way, and seen between two pixels: nothing was added, the next pictures will tell
        Lost,   // it moved, but not to anywhere that can be recognised
        Full,   // no room for more
    };

    // Rows of RGBA, four bytes a pixel. Every picture has to be as wide as the first; one may be taller or lower.
    // The last one is taken as it is, even in the middle of a movement.
    Step add(const std::vector<unsigned char>& pixels, int width, int height, bool last = false);

    int width() const { return width_; }
    int height() const { return width_ > 0 ? static_cast<int>(pixels_.size() / (static_cast<std::size_t>(width_) * 4)) : 0; }
    // Where the top of the last picture that was recognised lies in the tall one. Below zero when it was scrolled up
    // past the start.
    int position() const { return position_; }
    // The tall picture; the stitcher is empty afterwards.
    std::vector<unsigned char> take();

private:
    using Marks = std::vector<std::uint8_t>;  // how bright each of `cells_` stretches of each row is
    Marks marksOf(const unsigned char* pixels, int height) const;
    void write(const std::vector<unsigned char>& pixels, const Marks& marks, int height, int position, int fixedTop);

    int width_ = 0, cells_ = 0;
    int position_ = 0;
    int lastHeight_ = 0;
    int passed_ = 0;   // pictures in a row that were left out as Moving
    std::vector<unsigned char> pixels_;
    Marks marks_;      // of the tall picture
    Marks last_;       // of the last picture that was recognised
};
