#pragma once

#include <optional>
#include <string>

#include "theme.hpp"

// Colours made from a picture, in the manner of Material You: one "seed" colour is picked from the
// wallpaper, and a whole dark colour scheme (surfaces, accents and the text on them) is built from
// its hue. All the arithmetic is in OKLab, a colour space in which equal steps look about equal.
// Nothing here draws or reads the settings; the App decides when to use it.
namespace palette {

struct Seed {
    float hue = 264.0f;     // degrees, OKLCH
    float chroma = 0.12f;   // how colourful the dominant colour is (0 grey .. about 0.3)
    bool chromatic = false;  // false: the picture is (nearly) grey, so the defaults were used
};

// The default seed: the blue Tokyo Night has. Grey pictures get this, so they keep its look.
Seed defaultSeed();

// The dominant colour of a picture (RGBA, 8 bits, `stride` bytes per row). Pixels that are nearly
// transparent, very dark or very bright, or grey, say little about a picture's colour and count for less.
Seed seedFromPixels(const unsigned char* rgba, int width, int height, int stride);
// The same for an image file the gdk-pixbuf loaders read; nullopt when it cannot be read.
std::optional<Seed> seedFromFile(const std::string& path);

// The scheme for a seed. `colourfulness` is 1 for the normal amount; 0.5 .. 1.5 is the range offered.
theme::Scheme schemeFor(const Seed& seed, float colourfulness = 1.0f);

// A scheme part of the way (0..1) from one to another, mixed in OKLab.
theme::Scheme blend(const theme::Scheme& from, const theme::Scheme& to, float amount);

// WCAG contrast ratio (1..21) between two colours.
float contrast(const theme::Color& a, const theme::Color& b);

// For tests and the checks of a scheme: colour <-> OKLCH.
struct Lch {
    float l, c, h;
};
Lch toLch(const theme::Color& color);
theme::Color fromLch(float l, float c, float h);  // the chroma is lowered until it fits in sRGB

}  // namespace palette
