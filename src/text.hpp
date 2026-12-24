#pragma once

#include <pango/pangocairo.h>

#include <cstddef>
#include <string>
#include <vector>

#include "theme.hpp"

// Everything that affects how a piece of text looks once rasterized.
struct TextStyle {
    const char* family;
    float size;  // logical pixels (half pixels are fine)
    int weight;  // 100..900
    theme::Color color;
    // Icons are centred on their visible shape, text on its capital letters.
    bool icon = false;
    // More than one wraps at word boundaries; what does not fit ends in an ellipsis.
    int maxLines = 1;
    // The first litBytes bytes of the text are drawn in litColor instead (sung words).
    std::size_t litBytes = 0;
    theme::Color litColor{};
    // Several lines start at the top of their box instead of being centred in it, and the
    // text's own line breaks are kept.
    bool top = false;
    bool centred = false;  // each of several lines is centred, not only the block of them
};

// Rasterized text, in real pixels.
struct TextBitmap {
    int width = 0;
    int height = 0;
    // The point inside the bitmap that goes to the centre of the target box.
    float anchorX = 0;
    float anchorY = 0;
    // Where the line begins inside the bitmap, for left-aligned placement.
    float startX = 0;
    // Premultiplied ARGB32 as cairo stores it (B, G, R, A bytes in memory).
    std::vector<unsigned char> pixels;
};

// Lays out text with Pango and draws it with cairo.
class TextRasterizer {
public:
    TextRasterizer();
    ~TextRasterizer();
    TextRasterizer(const TextRasterizer&) = delete;
    TextRasterizer& operator=(const TextRasterizer&) = delete;

    // How many lines the text wraps to in this width (real pixels), at scale 1.
    int lineCount(const std::string& text, const TextStyle& style, int maxWidth) const;
    // maxWidth is in real pixels; longer text ends in an ellipsis. 0 = no limit.
    TextBitmap rasterize(const std::string& text, const TextStyle& style, float scale,
                         int maxWidth) const;

    // Prints a warning if the font is not installed and another would be used.
    void checkFont(const char* family) const;

private:
    PangoContext* context_ = nullptr;
};
