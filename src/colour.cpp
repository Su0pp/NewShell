#include "colour.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <format>

std::string Colour::hex() const { return std::format("#{:02x}{:02x}{:02x}", r, g, b); }

std::string Colour::rgb() const { return std::format("rgb({}, {}, {})", r, g, b); }

std::string Colour::hsl() const {
    const double x = r / 255.0, y = g / 255.0, z = b / 255.0;
    const double most = std::max({x, y, z}), least = std::min({x, y, z}), span = most - least;
    const double light = (most + least) / 2;
    double hue = 0, saturation = 0;
    if (span > 0) {
        saturation = span / (1 - std::abs(2 * light - 1));
        if (most == x) hue = std::fmod((y - z) / span + 6, 6);
        else if (most == y) hue = (z - x) / span + 2;
        else hue = (x - y) / span + 4;
    }
    return std::format("hsl({}, {}%, {}%)", std::lround(hue * 60) % 360, std::lround(saturation * 100), std::lround(light * 100));
}

std::string Colour::written(int format) const { return format == 1 ? rgb() : format == 2 ? hsl() : hex(); }

std::optional<Colour> Colour::parse(const std::string& text) {
    Colour colour;
    char rest = 0;
    if (std::sscanf(text.c_str(), "rgb(%d , %d , %d %c", &colour.r, &colour.g, &colour.b, &rest) == 4 && rest == ')') {
        if (std::min({colour.r, colour.g, colour.b}) < 0 || std::max({colour.r, colour.g, colour.b}) > 255) return std::nullopt;
        return colour;
    }
    std::string digits = text.starts_with('#') ? text.substr(1) : text;
    if (!std::ranges::all_of(digits, [](unsigned char c) { return std::isxdigit(c) != 0; })) return std::nullopt;
    if (digits.size() == 3) digits = {digits[0], digits[0], digits[1], digits[1], digits[2], digits[2]};
    if (digits.size() != 6) return std::nullopt;
    const long value = std::stol(digits, nullptr, 16);
    return Colour{static_cast<int>(value >> 16 & 0xff), static_cast<int>(value >> 8 & 0xff), static_cast<int>(value & 0xff)};
}
