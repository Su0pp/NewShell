#include "palette.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <memory>
#include <vector>

namespace palette {
namespace {

using theme::Color;
using theme::Scheme;

constexpr float pi = 3.14159265358979f;

float toLinear(float c) { return c <= 0.04045f ? c / 12.92f : std::pow((c + 0.055f) / 1.055f, 2.4f); }
float fromLinear(float c) { return c <= 0.0031308f ? c * 12.92f : 1.055f * std::pow(c, 1.0f / 2.4f) - 0.055f; }

struct Lab {
    float l, a, b;
};

Lab toLab(const Color& c) {
    const float r = toLinear(c.r), g = toLinear(c.g), b = toLinear(c.b);
    const float l = std::cbrt(0.4122214708f * r + 0.5363325363f * g + 0.0514459929f * b);
    const float m = std::cbrt(0.2119034982f * r + 0.6806995451f * g + 0.1073969566f * b);
    const float s = std::cbrt(0.0883024619f * r + 0.2817188376f * g + 0.6299787005f * b);
    return {0.2104542553f * l + 0.7936177850f * m - 0.0040720468f * s,
            1.9779984951f * l - 2.4285922050f * m + 0.4505937099f * s,
            0.0259040371f * l + 0.7827717662f * m - 0.8086757660f * s};
}

// Linear sRGB, which may lie outside 0..1.
std::array<float, 3> linearOf(const Lab& lab) {
    const float l_ = lab.l + 0.3963377774f * lab.a + 0.2158037573f * lab.b;
    const float m_ = lab.l - 0.1055613458f * lab.a - 0.0638541728f * lab.b;
    const float s_ = lab.l - 0.0894841775f * lab.a - 1.2914855480f * lab.b;
    const float l = l_ * l_ * l_, m = m_ * m_ * m_, s = s_ * s_ * s_;
    return {+4.0767416621f * l - 3.3077115913f * m + 0.2309699292f * s,
            -1.2684380046f * l + 2.6097574011f * m - 0.3413193965f * s,
            -0.0041960863f * l - 0.7034186147f * m + 1.7076147010f * s};
}

Color fromLab(const Lab& lab) {
    const auto rgb = linearOf(lab);
    const auto channel = [](float v) { return std::clamp(fromLinear(std::clamp(v, 0.0f, 1.0f)), 0.0f, 1.0f); };
    return {channel(rgb[0]), channel(rgb[1]), channel(rgb[2]), 1.0f};
}

bool inGamut(const Lab& lab) {
    constexpr float slack = 0.0005f;
    for (const float v : linearOf(lab)) {
        if (v < -slack || v > 1.0f + slack) return false;
    }
    return true;
}

float wrapDegrees(float h) {
    h = std::fmod(h, 360.0f);
    return h < 0 ? h + 360.0f : h;
}

float relativeLuminance(const Color& c) {
    return 0.2126f * toLinear(c.r) + 0.7152f * toLinear(c.g) + 0.0722f * toLinear(c.b);
}

// Material's "tone" (CIELAB lightness, 0 black .. 100 white) as OKLab lightness. For a grey the two are
// tied exactly: L_oklab is the cube root of the luminance, and L* is a function of the luminance.
float toneToL(float tone) {
    const float t = std::clamp(tone, 0.0f, 100.0f);
    const float y = t > 8.0f ? std::pow((t + 16.0f) / 116.0f, 3.0f) : t / 903.2963f;
    return std::cbrt(y);
}

Color tone(float t, float chroma, float hue) { return fromLch(toneToL(t), chroma, hue); }

// Moves a colour's lightness until its contrast with `against` reaches `wanted`, away from `against`.
Color withContrast(Color color, const Color& against, float wanted) {
    Lch lch = toLch(color);
    const bool lighter = relativeLuminance(color) >= relativeLuminance(against);
    for (int i = 0; i < 60 && contrast(color, against) < wanted; ++i) {
        lch.l = std::clamp(lch.l + (lighter ? 0.01f : -0.01f), 0.0f, 1.0f);
        color = fromLch(lch.l, lch.c, lch.h);
    }
    return color;
}

}  // namespace

Lch toLch(const Color& color) {
    const Lab lab = toLab(color);
    return {lab.l, std::hypot(lab.a, lab.b), wrapDegrees(std::atan2(lab.b, lab.a) * 180.0f / pi)};
}

Color fromLch(float l, float c, float h) {
    const float radians = h * pi / 180.0f;
    const auto at = [&](float chroma) { return Lab{l, chroma * std::cos(radians), chroma * std::sin(radians)}; };
    if (inGamut(at(c))) return fromLab(at(c));
    float low = 0.0f, high = c;
    for (int i = 0; i < 18; ++i) {
        const float mid = (low + high) * 0.5f;
        (inGamut(at(mid)) ? low : high) = mid;
    }
    return fromLab(at(low));
}

float contrast(const Color& a, const Color& b) {
    const float la = relativeLuminance(a), lb = relativeLuminance(b);
    return (std::max(la, lb) + 0.05f) / (std::min(la, lb) + 0.05f);
}

Seed defaultSeed() {
    const Lch blue = toLch(theme::tnBlue);
    return {blue.h, 0.12f, false};
}

Seed seedFromPixels(const unsigned char* rgba, int width, int height, int stride) {
    if (!rgba || width <= 0 || height <= 0) return defaultSeed();
    constexpr int bins = 36;  // ten degrees each
    std::array<double, bins> weight{};
    std::array<double, bins> chromaSum{};
    std::array<double, bins> sinSum{};
    std::array<double, bins> cosSum{};
    double counted = 0, total = 0;
    // A grid of at most about 64x64 samples is plenty.
    const int stepX = std::max(1, width / 64), stepY = std::max(1, height / 64);
    for (int y = 0; y < height; y += stepY) {
        for (int x = 0; x < width; x += stepX) {
            const unsigned char* p = rgba + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * 4;
            if (p[3] < 128) continue;
            const Lch lch = toLch({p[0] / 255.0f, p[1] / 255.0f, p[2] / 255.0f, 1.0f});
            total += 1;
            // Near-black, near-white and grey pixels have no hue worth taking.
            if (lch.l < 0.2f || lch.l > 0.96f || lch.c < 0.03f) continue;
            // Vivid pixels count for more, but a little only: a small bright logo must not beat the sky.
            const double w = std::min<double>(lch.c, 0.25) + 0.02;
            const int bin = std::min(bins - 1, static_cast<int>(lch.h / 10.0f));
            weight[bin] += w;
            chromaSum[bin] += lch.c * w;
            sinSum[bin] += std::sin(lch.h * pi / 180.0f) * w;
            cosSum[bin] += std::cos(lch.h * pi / 180.0f) * w;
            counted += 1;
        }
    }
    // Too little colour in the picture: keep the default look.
    if (total < 1 || counted / total < 0.03) return defaultSeed();

    // The strongest stretch of three neighbouring bins wins, so a hue split over a bin edge is not lost.
    int best = 0;
    double bestWeight = -1;
    for (int i = 0; i < bins; ++i) {
        const double sum = weight[i] + 0.5 * (weight[(i + 1) % bins] + weight[(i + bins - 1) % bins]);
        if (sum > bestWeight) {
            bestWeight = sum;
            best = i;
        }
    }
    double s = 0, c = 0, w = 0, chroma = 0;
    for (const int offset : {-1, 0, 1}) {
        const int i = (best + offset + bins) % bins;
        s += sinSum[i];
        c += cosSum[i];
        w += weight[i];
        chroma += chromaSum[i];
    }
    if (w <= 0) return defaultSeed();
    return {wrapDegrees(static_cast<float>(std::atan2(s, c) * 180.0 / pi)), static_cast<float>(chroma / w), true};
}

std::optional<Seed> seedFromFile(const std::string& path) {
    GError* error = nullptr;
    GdkPixbuf* raw = gdk_pixbuf_new_from_file_at_scale(path.c_str(), 160, 160, TRUE, &error);
    if (error) g_error_free(error);
    if (!raw) return std::nullopt;
    std::unique_ptr<GdkPixbuf, decltype(&g_object_unref)> pixbuf(raw, &g_object_unref);
    const int channels = gdk_pixbuf_get_n_channels(pixbuf.get());
    const int width = gdk_pixbuf_get_width(pixbuf.get()), height = gdk_pixbuf_get_height(pixbuf.get());
    const int stride = gdk_pixbuf_get_rowstride(pixbuf.get());
    const guchar* in = gdk_pixbuf_read_pixels(pixbuf.get());
    // The samples are taken from a copy in RGBA, whatever the loader made.
    std::vector<unsigned char> rgba(static_cast<std::size_t>(width) * height * 4);
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const guchar* p = in + static_cast<std::size_t>(y) * stride + static_cast<std::size_t>(x) * channels;
            unsigned char* q = &rgba[(static_cast<std::size_t>(y) * width + x) * 4];
            q[0] = p[0];
            q[1] = channels >= 3 ? p[1] : p[0];
            q[2] = channels >= 3 ? p[2] : p[0];
            q[3] = channels == 4 ? p[3] : 255;
        }
    }
    return seedFromPixels(rgba.data(), width, height, width * 4);
}

Scheme schemeFor(const Seed& seed, float colourfulness) {
    const float k = std::clamp(colourfulness, 0.0f, 2.0f);
    const float hue = seed.hue;
    // How colourful the main accent is follows the picture a little, within sensible limits.
    const float main = std::clamp(seed.chroma, 0.08f, 0.16f) * k;
    // As in Material You: the second accent is a muted version of the main hue (it is what selections and
    // toggles are drawn in, so it must go with every picture), and only the third one is turned.
    const float hueTwo = hue, hueThree = wrapDegrees(hue + 60.0f);
    const float neutral = 0.012f * k, variant = 0.022f * k;

    Scheme s{};
    s.surface = tone(7, neutral, hue);
    s.surfaceContainerLow = tone(9, neutral, hue);
    s.surfaceContainer = tone(11, neutral, hue);
    s.surfaceContainerHigh = tone(15, neutral, hue);
    s.surfaceContainerHighest = tone(20, neutral, hue);
    s.onSurface = tone(88, neutral * 0.8f, hue);
    s.onSurfaceVariant = tone(77, variant, hue);
    s.outline = tone(55, variant, hue);
    s.outlineVariant = tone(30, variant, hue);

    s.primary = tone(72, main, hue);
    s.onPrimary = tone(14, main * 0.8f, hue);
    s.primaryContainer = tone(27, main * 0.7f, hue);
    s.onPrimaryContainer = tone(90, main * 0.3f, hue);

    s.secondary = tone(74, main * 0.45f, hueTwo);
    s.onSecondary = tone(16, main * 0.35f, hueTwo);
    s.secondaryContainer = tone(29, main * 0.3f, hueTwo);
    s.onSecondaryContainer = tone(91, main * 0.2f, hueTwo);

    s.tertiary = tone(76, main * 0.8f, hueThree);
    s.onTertiary = tone(15, main * 0.6f, hueThree);
    s.tertiaryContainer = tone(26, main * 0.55f, hueThree);
    s.onTertiaryContainer = tone(91, main * 0.25f, hueThree);

    // Text must stay readable whatever the hue and the amount of colour do to the lightness.
    s.onSurface = withContrast(s.onSurface, s.surfaceContainerHighest, 7.0f);
    s.onSurfaceVariant = withContrast(s.onSurfaceVariant, s.surfaceContainerHighest, 4.5f);
    s.onPrimary = withContrast(s.onPrimary, s.primary, 4.5f);
    s.onPrimaryContainer = withContrast(s.onPrimaryContainer, s.primaryContainer, 4.5f);
    s.onSecondary = withContrast(s.onSecondary, s.secondary, 4.5f);
    s.onSecondaryContainer = withContrast(s.onSecondaryContainer, s.secondaryContainer, 4.5f);
    s.onTertiary = withContrast(s.onTertiary, s.tertiary, 4.5f);
    s.onTertiaryContainer = withContrast(s.onTertiaryContainer, s.tertiaryContainer, 4.5f);
    return s;
}

Scheme blend(const Scheme& from, const Scheme& to, float amount) {
    const float t = std::clamp(amount, 0.0f, 1.0f);
    // The ends are the schemes themselves, to the last bit (Tokyo Night must come back exactly).
    if (t <= 0.0f) return from;
    if (t >= 1.0f) return to;
    const auto mixed = [&](const Color& a, const Color& b) {
        const Lab x = toLab(a), y = toLab(b);
        return fromLab({x.l + (y.l - x.l) * t, x.a + (y.a - x.a) * t, x.b + (y.b - x.b) * t});
    };
    Scheme out{};
    out.surface = mixed(from.surface, to.surface);
    out.surfaceContainerLow = mixed(from.surfaceContainerLow, to.surfaceContainerLow);
    out.surfaceContainer = mixed(from.surfaceContainer, to.surfaceContainer);
    out.surfaceContainerHigh = mixed(from.surfaceContainerHigh, to.surfaceContainerHigh);
    out.surfaceContainerHighest = mixed(from.surfaceContainerHighest, to.surfaceContainerHighest);
    out.onSurface = mixed(from.onSurface, to.onSurface);
    out.onSurfaceVariant = mixed(from.onSurfaceVariant, to.onSurfaceVariant);
    out.outline = mixed(from.outline, to.outline);
    out.outlineVariant = mixed(from.outlineVariant, to.outlineVariant);
    out.primary = mixed(from.primary, to.primary);
    out.onPrimary = mixed(from.onPrimary, to.onPrimary);
    out.primaryContainer = mixed(from.primaryContainer, to.primaryContainer);
    out.onPrimaryContainer = mixed(from.onPrimaryContainer, to.onPrimaryContainer);
    out.secondary = mixed(from.secondary, to.secondary);
    out.onSecondary = mixed(from.onSecondary, to.onSecondary);
    out.secondaryContainer = mixed(from.secondaryContainer, to.secondaryContainer);
    out.onSecondaryContainer = mixed(from.onSecondaryContainer, to.onSecondaryContainer);
    out.tertiary = mixed(from.tertiary, to.tertiary);
    out.onTertiary = mixed(from.onTertiary, to.onTertiary);
    out.tertiaryContainer = mixed(from.tertiaryContainer, to.tertiaryContainer);
    out.onTertiaryContainer = mixed(from.onTertiaryContainer, to.onTertiaryContainer);
    return out;
}

}  // namespace palette
