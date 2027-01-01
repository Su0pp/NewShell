// Colours and blurred backgrounds made from a cover.
#include "builder.hpp"

using namespace drawing;

namespace {

struct Hsl {
    float h, s, l;
};

Hsl toHsl(float r, float g, float b) {
    const float high = std::max({r, g, b}), low = std::min({r, g, b});
    const float l = (high + low) / 2, d = high - low;
    if (d < 1e-6f) return {0, 0, l};
    const float s = d / (1 - std::abs(2 * l - 1));
    float h;
    if (high == r) h = std::fmod((g - b) / d, 6.0f);
    else if (high == g) h = (b - r) / d + 2;
    else h = (r - g) / d + 4;
    h /= 6;
    if (h < 0) h += 1;
    return {h, s, l};
}

theme::Color fromHsl(float h, float s, float l) {
    const float c = (1 - std::abs(2 * l - 1)) * s;
    const float x = c * (1 - std::abs(std::fmod(h * 6, 2.0f) - 1));
    const float m = l - c / 2;
    float r = 0, g = 0, b = 0;
    switch (static_cast<int>(h * 6) % 6) {
        case 0: r = c; g = x; break;
        case 1: r = x; g = c; break;
        case 2: g = c; b = x; break;
        case 3: g = x; b = c; break;
        case 4: r = x; b = c; break;
        default: r = c; b = x; break;
    }
    return {r + m, g + m, b + m, 1.0f};
}

// The picture averaged down to side × side pixels (premultiplied RGBA).
std::vector<float> shrink(const Image& image, int side) {
    std::vector<float> out(static_cast<std::size_t>(side) * side * 4, 0.0f);
    if (image.size <= 0) return out;
    if (image.size < side) {  // a small cover is enlarged, not averaged
        for (int y = 0; y < side; ++y) {
            for (int x = 0; x < side; ++x) {
                const unsigned char* pixel = &image.pixels[(static_cast<std::size_t>(y * image.size / side) *
                                                                image.size + x * image.size / side) * 4];
                for (int k = 0; k < 4; ++k) out[(static_cast<std::size_t>(y) * side + x) * 4 + k] = pixel[k] / 255.0f;
            }
        }
        return out;
    }
    std::vector<int> counts(static_cast<std::size_t>(side) * side, 0);
    for (int y = 0; y < image.size; ++y) {
        for (int x = 0; x < image.size; ++x) {
            const int cell = (y * side / image.size) * side + x * side / image.size;
            const unsigned char* pixel = &image.pixels[(static_cast<std::size_t>(y) * image.size + x) * 4];
            for (int k = 0; k < 4; ++k) out[cell * 4 + k] += pixel[k] / 255.0f;
            ++counts[cell];
        }
    }
    for (int cell = 0; cell < side * side; ++cell) {
        if (counts[cell] == 0) continue;
        for (int k = 0; k < 4; ++k) out[cell * 4 + k] /= counts[cell];
    }
    return out;
}

}  // namespace

std::optional<CoverTint> coverTint(const Image& cover) {
    const std::vector<float> small = shrink(cover, 16);
    double r = 0, g = 0, b = 0, weight = 0;
    for (std::size_t i = 0; i + 3 < small.size(); i += 4) {
        const float a = small[i + 3];
        if (a < 0.05f) continue;
        const float pr = small[i] / a, pg = small[i + 1] / a, pb = small[i + 2] / a;
        const Hsl hsl = toHsl(pr, pg, pb);
        const double k = hsl.s * hsl.s * std::max(0.05f, 1 - std::abs(hsl.l - 0.5f) * 1.6f) + 0.001;
        r += pr * k;
        g += pg * k;
        b += pb * k;
        weight += k;
    }
    if (weight <= 0) return std::nullopt;
    const Hsl average = toHsl(static_cast<float>(r / weight), static_cast<float>(g / weight),
                              static_cast<float>(b / weight));
    if (average.s < 0.12f) return std::nullopt;
    return CoverTint{fromHsl(average.h, std::clamp(average.s, 0.5f, 0.9f), 0.76f),
                     fromHsl(average.h, std::min(0.5f, average.s), 0.13f),
                     fromHsl(average.h, std::min(0.55f, average.s * 0.7f), 0.3f)};
}

std::shared_ptr<const Image> blurredCover(const Image& cover) {
    // A gaussian blur of about a third of 48 px at the size the player card shows it (bar-new
    // blurs the 240 px copy by 48 px): three box passes of radius 6 on 160 px come to that.
    constexpr int side = 160, radius = 6, span = 2 * radius + 1;
    std::vector<float> pixels = shrink(cover, side);
    std::vector<float> scratch(pixels.size());
    for (int pass = 0; pass < 3; ++pass) {
        for (int direction = 0; direction < 2; ++direction) {
            for (int y = 0; y < side; ++y) {
                for (int x = 0; x < side; ++x) {
                    for (int k = 0; k < 4; ++k) {
                        float sum = 0;
                        for (int d = -radius; d <= radius; ++d) {
                            const int sx = direction == 0 ? std::clamp(x + d, 0, side - 1) : x;
                            const int sy = direction == 1 ? std::clamp(y + d, 0, side - 1) : y;
                            sum += pixels[(sy * side + sx) * 4 + k];
                        }
                        scratch[(y * side + x) * 4 + k] = sum / span;
                    }
                }
            }
            pixels.swap(scratch);
        }
    }
    auto image = std::make_shared<Image>();
    image->id = newImageId();
    image->size = side;
    image->pixels.resize(pixels.size());
    for (std::size_t i = 0; i < pixels.size(); ++i)
        image->pixels[i] = static_cast<unsigned char>(std::clamp(pixels[i], 0.0f, 1.0f) * 255 + 0.5f);
    return image;
}
