#pragma once

#include <optional>
#include <string>

// A colour as eight bits a channel, and how it is written.
struct Colour {
    int r = 0, g = 0, b = 0;

    std::string hex() const;  // "#7aa2f7"
    std::string rgb() const;  // "rgb(122, 162, 247)"
    std::string hsl() const;  // "hsl(221, 89%, 72%)"
    std::string written(int format) const;  // 0 hex, 1 rgb, 2 hsl: the `colorFormat` setting
    // "#7aa2f7", "7aa2f7", "#abc" or "rgb(1, 2, 3)".
    static std::optional<Colour> parse(const std::string& text);
};
