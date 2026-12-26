#include "capture_overlay.hpp"

#include <cairo.h>
#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <format>
#include <fstream>
#include <stdexcept>

#include "app.hpp"
#include "desktop.hpp"
#include "settings.hpp"

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace shot {

std::string folder() {
    if (const char* chosen = std::getenv("NEWSHELL_SHOTS"); chosen && *chosen) return chosen;
    const char* home = std::getenv("HOME");
    return std::string(home && *home ? home : "/tmp") + "/Pictures/Screenshots";
}

namespace {

std::string stamp() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char text[40];
    std::strftime(text, sizeof text, "%Y-%m-%d_%H-%M-%S", &local);
    return text;
}

// The runtime directory, for a picture that is only copied.
std::string scratch() {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    return std::string(runtime && *runtime ? runtime : "/tmp") + "/newshell-copy.png";
}

bool imageFile(const std::string& name) {
    for (const char* ending : {".png", ".jpg", ".jpeg", ".webp"})
        if (name.size() > std::string(ending).size() && name.ends_with(ending)) return true;
    return false;
}

bool videoFile(const std::string& name) {
    for (const char* ending : {".mp4", ".mkv", ".webm"})
        if (name.size() > std::string(ending).size() && name.ends_with(ending)) return true;
    return false;
}

// Draws the marks on a plain RGBA picture of `width` x `height` that starts at (cropX, cropY) in the
// pixels the marks' scale leads to.
void burn(std::vector<guchar>& pixels, int width, int height, const std::vector<CaptureMark>& marks, float scale, int cropX,
          int cropY) {
    if (marks.empty()) return;
    cairo_surface_t* surface = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, width, height);
    if (cairo_surface_status(surface) != CAIRO_STATUS_SUCCESS) {
        cairo_surface_destroy(surface);
        return;
    }
    cairo_surface_flush(surface);
    unsigned char* data = cairo_image_surface_get_data(surface);
    const int stride = cairo_image_surface_get_stride(surface);
    for (int row = 0; row < height; ++row) {
        const guchar* from = &pixels[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) * 4];
        std::uint32_t* to = reinterpret_cast<std::uint32_t*>(data + static_cast<std::ptrdiff_t>(row) * stride);
        for (int column = 0; column < width; ++column, from += 4) {
            const unsigned a = from[3];
            to[column] = (a << 24) | (static_cast<unsigned>(from[0]) * a / 255 << 16) | (static_cast<unsigned>(from[1]) * a / 255 << 8) |
                         (static_cast<unsigned>(from[2]) * a / 255);
        }
    }
    cairo_surface_mark_dirty(surface);
    cairo_t* cr = cairo_create(surface);
    cairo_set_line_cap(cr, CAIRO_LINE_CAP_ROUND);
    cairo_set_line_join(cr, CAIRO_LINE_JOIN_ROUND);
    const auto at = [&](const std::pair<float, float>& p) {
        return std::pair<double, double>{static_cast<double>(p.first * scale) - cropX, static_cast<double>(p.second * scale) - cropY};
    };
    for (const CaptureMark& mark : marks) {
        if (mark.points.empty() || captureMarkBrush(mark.tool)) continue;  // already in the pixels
        const theme::Color c = captureMarkColors[std::clamp(mark.color, 0, captureMarkColorCount - 1)];
        const double w = static_cast<double>(captureMarkWidth(mark.tool, mark.size) * scale);
        const auto a = at(mark.points.front());
        const auto z = at(mark.points.back());
        cairo_set_line_width(cr, w);
        switch (mark.tool) {
            case CaptureMark::Pen:
                cairo_set_source_rgb(cr, c.r, c.g, c.b);
                cairo_move_to(cr, a.first, a.second);
                if (mark.points.size() == 1) cairo_line_to(cr, a.first, a.second);
                for (std::size_t i = 1; i < mark.points.size(); ++i) {
                    const auto p = at(mark.points[i]);
                    cairo_line_to(cr, p.first, p.second);
                }
                cairo_stroke(cr);
                break;
            case CaptureMark::Arrow: {
                cairo_set_source_rgb(cr, c.r, c.g, c.b);
                cairo_move_to(cr, a.first, a.second);
                cairo_line_to(cr, z.first, z.second);
                cairo_stroke(cr);
                const double dx = a.first - z.first, dy = a.second - z.second;
                const double length = std::sqrt(dx * dx + dy * dy);
                if (length < 1) break;
                const double head = std::min(std::max(26.0 * static_cast<double>(scale), w * 4), length * 0.5);
                const double angle = std::atan2(dy, dx);
                for (const double turn : {0.5, -0.5}) {
                    cairo_move_to(cr, z.first, z.second);
                    cairo_line_to(cr, z.first + head * std::cos(angle + turn), z.second + head * std::sin(angle + turn));
                    cairo_stroke(cr);
                }
                break;
            }
            case CaptureMark::Box:
                cairo_set_source_rgb(cr, c.r, c.g, c.b);
                cairo_rectangle(cr, std::min(a.first, z.first), std::min(a.second, z.second), std::abs(z.first - a.first),
                                std::abs(z.second - a.second));
                cairo_stroke(cr);
                break;
            case CaptureMark::Highlight:
                cairo_set_source_rgba(cr, c.r, c.g, c.b, 0.38);
                cairo_rectangle(cr, std::min(a.first, z.first), std::min(a.second, z.second), std::abs(z.first - a.first),
                                std::abs(z.second - a.second));
                cairo_fill(cr);
                break;
            default: break;
        }
    }
    cairo_destroy(cr);
    cairo_surface_flush(surface);
    for (int row = 0; row < height; ++row) {
        const std::uint32_t* from = reinterpret_cast<const std::uint32_t*>(data + static_cast<std::ptrdiff_t>(row) * stride);
        guchar* to = &pixels[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) * 4];
        for (int column = 0; column < width; ++column, to += 4) {
            const std::uint32_t v = from[column];
            const unsigned a = v >> 24;
            const unsigned r = (v >> 16) & 255, g = (v >> 8) & 255, b = v & 255;
            if (a == 0 || a == 255) {
                to[0] = static_cast<guchar>(r);
                to[1] = static_cast<guchar>(g);
                to[2] = static_cast<guchar>(b);
            } else {
                to[0] = static_cast<guchar>(std::min(255u, r * 255 / a));
                to[1] = static_cast<guchar>(std::min(255u, g * 255 / a));
                to[2] = static_cast<guchar>(std::min(255u, b * 255 / a));
            }
            to[3] = static_cast<guchar>(a);
        }
    }
    cairo_surface_destroy(surface);
}

// Cuts the area out of the picture, draws the marks on it and encodes it as a PNG.
bool cutPng(const Image& image, int& x, int& y, int& width, int& height, const std::vector<CaptureMark>& marks, float markScale,
            std::string& png, std::string& error) {
    const int imageWidth = image.size, imageHeight = image.height ? image.height : image.size;
    x = std::clamp(x, 0, std::max(0, imageWidth - 1));
    y = std::clamp(y, 0, std::max(0, imageHeight - 1));
    width = std::clamp(width, 1, imageWidth - x);
    height = std::clamp(height, 1, imageHeight - y);
    if (image.pixels.size() < static_cast<std::size_t>(imageWidth) * static_cast<std::size_t>(imageHeight) * 4) {
        error = "there is no picture to cut from";
        return false;
    }
    // The brushes change the picture itself, the whole of it, so a stroke's edge comes out the same
    // wherever the area is cut.
    const std::vector<unsigned char>* source = &image.pixels;
    std::vector<unsigned char> brushed;
    if (anyBrush(marks)) {
        brushed = image.pixels;
        Brushes(image.pixels, imageWidth, imageHeight, markScale).paintAll(marks, brushed);
        source = &brushed;
    }
    // Premultiplied to plain: a screen is opaque, so this is a plain copy almost always.
    std::vector<guchar> pixels(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    for (int row = 0; row < height; ++row) {
        const unsigned char* from = &(*source)[(static_cast<std::size_t>(y + row) * static_cast<std::size_t>(imageWidth) +
                                                static_cast<std::size_t>(x)) * 4];
        guchar* to = &pixels[static_cast<std::size_t>(row) * static_cast<std::size_t>(width) * 4];
        for (int column = 0; column < width; ++column, from += 4, to += 4) {
            const int a = from[3];
            if (a == 255 || a == 0) {
                to[0] = from[0];
                to[1] = from[1];
                to[2] = from[2];
            } else {
                to[0] = static_cast<guchar>(std::min(255, from[0] * 255 / a));
                to[1] = static_cast<guchar>(std::min(255, from[1] * 255 / a));
                to[2] = static_cast<guchar>(std::min(255, from[2] * 255 / a));
            }
            to[3] = static_cast<guchar>(a);
        }
    }
    burn(pixels, width, height, marks, markScale, x, y);
    GdkPixbuf* pixbuf = gdk_pixbuf_new_from_data(pixels.data(), GDK_COLORSPACE_RGB, TRUE, 8, width, height, width * 4,
                                                 nullptr, nullptr);
    if (!pixbuf) {
        error = "cannot make the picture";
        return false;
    }
    gchar* encoded = nullptr;
    gsize encodedSize = 0;
    GError* gerror = nullptr;
    const bool ok = gdk_pixbuf_save_to_buffer(pixbuf, &encoded, &encodedSize, "png", &gerror, nullptr);
    g_object_unref(pixbuf);
    if (!ok) {
        error = gerror && gerror->message ? gerror->message : "cannot encode the picture";
        if (gerror) g_error_free(gerror);
        return false;
    }
    png.assign(encoded, encodedSize);
    g_free(encoded);
    return true;
}

}  // namespace

bool anyBrush(const std::vector<CaptureMark>& marks) {
    return std::ranges::any_of(marks, [](const CaptureMark& mark) { return captureMarkBrush(mark.tool) && !mark.points.empty(); });
}

Brushes::Brushes(const std::vector<unsigned char>& pixels, int width, int height, float scale)
    : pixels_(pixels), width_(width), height_(height), scale_(scale > 0 ? scale : 1) {}

const std::vector<unsigned char>& Brushes::source(int tool) {
    const std::size_t w = static_cast<std::size_t>(width_), h = static_cast<std::size_t>(height_);
    if (tool == CaptureMark::Pixelate) {
        if (!pixelated_.empty()) return pixelated_;
        // Squares of about 12 surface pixels, each the average of what was in it.
        const int block = std::max(4, static_cast<int>(std::lround(12 * scale_)));
        pixelated_.resize(pixels_.size());
        for (int y0 = 0; y0 < height_; y0 += block) {
            const int y1 = std::min(height_, y0 + block);
            for (int x0 = 0; x0 < width_; x0 += block) {
                const int x1 = std::min(width_, x0 + block);
                std::uint64_t sum[4] = {0, 0, 0, 0};
                for (int y = y0; y < y1; ++y) {
                    const unsigned char* p = &pixels_[(static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x0)) * 4];
                    for (int x = x0; x < x1; ++x, p += 4)
                        for (int c = 0; c < 4; ++c) sum[c] += p[c];
                }
                const std::uint64_t n = static_cast<std::uint64_t>(x1 - x0) * static_cast<std::uint64_t>(y1 - y0);
                unsigned char average[4];
                for (int c = 0; c < 4; ++c) average[c] = static_cast<unsigned char>((sum[c] + n / 2) / n);
                for (int y = y0; y < y1; ++y) {
                    unsigned char* q = &pixelated_[(static_cast<std::size_t>(y) * w + static_cast<std::size_t>(x0)) * 4];
                    for (int x = x0; x < x1; ++x, q += 4) std::copy(average, average + 4, q);
                }
            }
        }
        return pixelated_;
    }
    if (!blurred_.empty()) return blurred_;
    // A strong blur, worked out at a quarter of the size (and three box blurs there, which come close
    // to a gaussian), then scaled back up smoothly.
    const int f = std::max(1, static_cast<int>(std::lround(4 * scale_)));
    const int sw = (width_ + f - 1) / f, sh = (height_ + f - 1) / f;
    std::vector<float> small(static_cast<std::size_t>(sw) * static_cast<std::size_t>(sh) * 4, 0.0f);
    for (int sy = 0; sy < sh; ++sy) {
        for (int sx = 0; sx < sw; ++sx) {
            float sum[4] = {0, 0, 0, 0};
            int n = 0;
            for (int y = sy * f; y < std::min(height_, sy * f + f); ++y) {
                const unsigned char* p = &pixels_[(static_cast<std::size_t>(y) * w + static_cast<std::size_t>(sx * f)) * 4];
                for (int x = sx * f; x < std::min(width_, sx * f + f); ++x, p += 4, ++n)
                    for (int c = 0; c < 4; ++c) sum[c] += p[c];
            }
            float* q = &small[(static_cast<std::size_t>(sy) * static_cast<std::size_t>(sw) + static_cast<std::size_t>(sx)) * 4];
            for (int c = 0; c < 4; ++c) q[c] = sum[c] / static_cast<float>(std::max(1, n));
        }
    }
    constexpr int radius = 3;
    std::vector<float> line(static_cast<std::size_t>(std::max(sw, sh)) * 4);
    const auto pass = [&](int count, int length, std::size_t stride, std::size_t step, std::size_t start) {
        // A running box average along one row or column, with its ends held.
        for (int i = 0; i < count; ++i) {
            const std::size_t base = start + static_cast<std::size_t>(i) * stride;
            for (int j = 0; j < length; ++j)
                for (int c = 0; c < 4; ++c) line[static_cast<std::size_t>(j) * 4 + static_cast<std::size_t>(c)] = small[base + static_cast<std::size_t>(j) * step + static_cast<std::size_t>(c)];
            for (int c = 0; c < 4; ++c) {
                const auto at = [&](int j) { return line[static_cast<std::size_t>(std::clamp(j, 0, length - 1)) * 4 + static_cast<std::size_t>(c)]; };
                float sum = 0;
                for (int j = -radius; j <= radius; ++j) sum += at(j);
                for (int j = 0; j < length; ++j) {
                    small[base + static_cast<std::size_t>(j) * step + static_cast<std::size_t>(c)] = sum / (2 * radius + 1);
                    sum += at(j + radius + 1) - at(j - radius);
                }
            }
        }
    };
    for (int round = 0; round < 3; ++round) {
        pass(sh, sw, static_cast<std::size_t>(sw) * 4, 4, 0);                     // rows
        pass(sw, sh, 4, static_cast<std::size_t>(sw) * 4, 0);                     // columns
    }
    blurred_.resize(pixels_.size());
    for (int y = 0; y < height_; ++y) {
        const float fy = std::clamp((static_cast<float>(y) + 0.5f) / static_cast<float>(f) - 0.5f, 0.0f, static_cast<float>(sh - 1));
        const int y0 = static_cast<int>(fy), y1 = std::min(sh - 1, y0 + 1);
        const float ty = fy - static_cast<float>(y0);
        unsigned char* q = &blurred_[static_cast<std::size_t>(y) * w * 4];
        for (int x = 0; x < width_; ++x, q += 4) {
            const float fx = std::clamp((static_cast<float>(x) + 0.5f) / static_cast<float>(f) - 0.5f, 0.0f, static_cast<float>(sw - 1));
            const int x0 = static_cast<int>(fx), x1 = std::min(sw - 1, x0 + 1);
            const float tx = fx - static_cast<float>(x0);
            const auto at = [&](int xx, int yy) {
                return &small[(static_cast<std::size_t>(yy) * static_cast<std::size_t>(sw) + static_cast<std::size_t>(xx)) * 4];
            };
            const float *a = at(x0, y0), *b = at(x1, y0), *c = at(x0, y1), *d = at(x1, y1);
            for (int k = 0; k < 4; ++k) {
                const float top = a[k] + (b[k] - a[k]) * tx, bottom = c[k] + (d[k] - c[k]) * tx;
                q[k] = static_cast<unsigned char>(std::clamp(top + (bottom - top) * ty + 0.5f, 0.0f, 255.0f));
            }
        }
    }
    (void)h;
    return blurred_;
}

void Brushes::paint(int tool, std::pair<float, float> a, std::pair<float, float> b, float width,
                    std::vector<unsigned char>& into) {
    if (!captureMarkBrush(tool) || into.size() != pixels_.size() || pixels_.size() < static_cast<std::size_t>(width_) * static_cast<std::size_t>(height_) * 4)
        return;
    const std::vector<unsigned char>& from = source(tool);
    const float ax = a.first * scale_, ay = a.second * scale_, bx = b.first * scale_, by = b.second * scale_;
    const float r = std::max(0.5f, width * scale_ / 2);
    const int x0 = std::max(0, static_cast<int>(std::floor(std::min(ax, bx) - r)));
    const int x1 = std::min(width_ - 1, static_cast<int>(std::ceil(std::max(ax, bx) + r)));
    const int y0 = std::max(0, static_cast<int>(std::floor(std::min(ay, by) - r)));
    const int y1 = std::min(height_ - 1, static_cast<int>(std::ceil(std::max(ay, by) + r)));
    const float dx = bx - ax, dy = by - ay, length2 = dx * dx + dy * dy;
    for (int y = y0; y <= y1; ++y) {
        for (int x = x0; x <= x1; ++x) {
            // How far the middle of the pixel is from the stretch.
            const float px = static_cast<float>(x) + 0.5f - ax, py = static_cast<float>(y) + 0.5f - ay;
            const float t = length2 > 0 ? std::clamp((px * dx + py * dy) / length2, 0.0f, 1.0f) : 0.0f;
            const float ex = px - t * dx, ey = py - t * dy;
            if (ex * ex + ey * ey > r * r) continue;
            const std::size_t at = (static_cast<std::size_t>(y) * static_cast<std::size_t>(width_) + static_cast<std::size_t>(x)) * 4;
            std::copy(&from[at], &from[at] + 4, &into[at]);
        }
    }
}

void Brushes::paintEnd(const CaptureMark& mark, std::vector<unsigned char>& into) {
    if (mark.points.empty()) return;
    const auto& last = mark.points.back();
    const auto& before = mark.points.size() > 1 ? mark.points[mark.points.size() - 2] : last;
    paint(mark.tool, before, last, captureMarkWidth(mark.tool, mark.size), into);
}

void Brushes::paintAll(const std::vector<CaptureMark>& marks, std::vector<unsigned char>& into) {
    for (const CaptureMark& mark : marks) {
        if (!captureMarkBrush(mark.tool) || mark.points.empty()) continue;
        const float width = captureMarkWidth(mark.tool, mark.size);
        if (mark.points.size() == 1) paint(mark.tool, mark.points[0], mark.points[0], width, into);
        for (std::size_t i = 1; i < mark.points.size(); ++i) paint(mark.tool, mark.points[i - 1], mark.points[i], width, into);
    }
}

Saved finish(const std::string& encodedPng, bool copy, bool save, Saved result);

Saved write(const Image& image, int x, int y, int width, int height, bool copy, bool save,
            const std::vector<CaptureMark>& marks, float markScale) {
    Saved result;
    std::string encoded;
    if (!cutPng(image, x, y, width, height, marks, markScale, encoded, result.error)) return result;
    return finish(encoded, copy, save, result);
}

Saved finish(const std::string& encodedPng, bool copy, bool save, Saved result) {
    const std::string& encoded = encodedPng;
    const std::size_t encodedSize = encoded.size();

    std::string path;
    if (save) {
        std::error_code code;
        const std::string directory = folder();
        fs::create_directories(directory, code);
        const std::string base = directory + "/Screenshot_" + stamp();
        path = base + ".png";
        for (int n = 2; fs::exists(path, code) && n < 100; ++n) path = std::format("{}_{}.png", base, n);
    } else if (copy) {
        path = scratch();
    }
    if (!path.empty()) {
        std::ofstream out(path, std::ios::binary | std::ios::trunc);
        out.write(encoded.data(), static_cast<std::streamsize>(encodedSize));
        out.close();
        if (!out) {
            result.error = "cannot write " + path;
            return result;
        }
        result.saved = save;
        if (save) result.path = path;
    }
    if (copy && !path.empty())
        result.copied = launchCommand({"sh", "-c", "wl-copy --type image/png < \"$1\"", "sh", path});
    return result;
}

namespace {

std::string ocrBase() {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    return std::string(runtime && *runtime ? runtime : "/tmp") + "/newshell-ocr";
}

}  // namespace

OcrStart ocrStart(const Image& image, int x, int y, int width, int height, const std::vector<CaptureMark>& marks,
                  float markScale) {
    OcrStart start;
    std::string png;
    if (!cutPng(image, x, y, width, height, marks, markScale, png, start.error)) return start;
    const std::string base = ocrBase();
    for (const char* ending : {".png", ".txt", ".done", ".err"}) {
        std::error_code code;
        fs::remove(base + ending, code);
    }
    {
        std::ofstream out(base + ".png", std::ios::binary | std::ios::trunc);
        out.write(png.data(), static_cast<std::streamsize>(png.size()));
        out.close();
        if (!out) {
            start.error = "cannot write " + base + ".png";
            return start;
        }
    }
    // tesseract writes <base>.txt itself; the text is copied once it is done.
    static const char* script = R"sh(img="$1"; out="$2"; lang="$3"
if ! command -v tesseract >/dev/null 2>&1; then
  echo "tesseract is not installed" > "$out.err"; : > "$out.done"; exit 0
fi
if [ -n "$lang" ]; then
  tesseract "$img" "$out" -l "$lang" >/dev/null 2>"$out.log"
else
  tesseract "$img" "$out" >/dev/null 2>"$out.log"
fi
if [ ! -f "$out.txt" ]; then
  tail -n 3 "$out.log" > "$out.err" 2>/dev/null
elif grep -q '[^[:space:]]' "$out.txt"; then
  wl-copy < "$out.txt"
fi
: > "$out.done")sh";
    const char* lang = std::getenv("NEWSHELL_OCR_LANG");
    if (!launchCommand({"sh", "-c", script, "sh", base + ".png", base, lang ? lang : ""})) {
        start.error = "cannot start tesseract";
        return start;
    }
    start.out = base;
    return start;
}

OcrResult ocrPoll(const std::string& out) {
    OcrResult result;
    struct stat info{};
    if (stat((out + ".done").c_str(), &info) != 0) return result;
    result.done = true;
    const auto readAll = [](const std::string& file) {
        std::ifstream in(file);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    };
    result.error = readAll(out + ".err");
    while (!result.error.empty() && (result.error.back() == '\n' || result.error.back() == ' ')) result.error.pop_back();
    result.text = readAll(out + ".txt");
    return result;
}

std::vector<Recent> recent(std::size_t count) {
    struct Item {
        Recent recent;
        fs::file_time_type time;
    };
    std::vector<Item> items;
    std::error_code code;
    const std::vector<std::string> folders = {folder(), [] {
                                                  const char* chosen = std::getenv("NEWSHELL_RECORDINGS");
                                                  if (chosen && *chosen) return std::string(chosen);
                                                  const char* home = std::getenv("HOME");
                                                  return std::string(home && *home ? home : "/tmp") + "/Videos/Recordings";
                                              }()};
    for (const std::string& directory : folders) {
        for (const fs::directory_entry& entry : fs::directory_iterator(directory, code)) {
            const std::string name = entry.path().filename().string();
            const bool video = videoFile(name);
            if (!video && !imageFile(name)) continue;
            std::error_code stat;
            if (!entry.is_regular_file(stat)) continue;
            items.push_back({{entry.path().string(), name, video}, entry.last_write_time(stat)});
        }
        code.clear();
    }
    std::ranges::sort(items, [](const Item& a, const Item& b) { return a.time > b.time; });
    std::vector<Recent> out;
    for (const Item& item : items) {
        if (out.size() >= count) break;
        out.push_back(item.recent);
    }
    return out;
}

}  // namespace shot

// ---- The overlay ----------------------------------------------------------------------

namespace {

constexpr float minimumSide = 4;
constexpr float grabDistance = 8;

}  // namespace

CaptureOverlay::CaptureOverlay(App& app, wl_output* output, std::string outputName, std::shared_ptr<const Image> frozen,
                               std::vector<CaptureWindow> windows, bool record)
    : app_(app), outputName_(std::move(outputName)), frozen_(std::move(frozen)), windows_(std::move(windows)) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        .preferred_buffer_scale = onPreferredBufferScale,
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure = onConfigure,
        .closed = onClosed,
    };
    static const wp_fractional_scale_v1_listener fractionalListener = {
        .preferred_scale = onFractionalScale,
    };

    const Settings& settings = Settings::get();
    copy_ = settings.captureCopy();
    save_ = settings.captureSave();
    delay_ = settings.captureDelay();
    audioDesktop_ = settings.captureAudioDesktop();
    audioMic_ = settings.captureAudioMic();
    record_ = record;
    present_.setTarget(1.0f);

    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }

    // The namespace "capture" lets a layer rule (noanim) keep the compositor from fading it out
    // of a picture taken right after it closes.
    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(app_.layerShell(), surface_, output,
                                                          ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "capture");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(layerSurface_, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_,
                                                     ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    wl_surface_commit(surface_);
}

CaptureOverlay::~CaptureOverlay() {
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void CaptureOverlay::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void CaptureOverlay::close() {
    if (!open_) return;
    open_ = false;
    present_.setTarget(0.0f);
    // Gives the keyboard back at once.
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_,
                                                     ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    requestRedraw();
}

void CaptureOverlay::dismiss() {
    if (!open_) return;
    if (recentsOpen_) {
        recentsOpen_ = false;
        requestRedraw();
        return;
    }
    close();
}

std::optional<CaptureOverlay::Request> CaptureOverlay::takeRequest() { return std::exchange(request_, std::nullopt); }

void CaptureOverlay::picturesChanged() {
    if (open_ && recentsOpen_) requestRedraw();
}

// ---- Choosing -----------------------------------------------------------------------

void CaptureOverlay::setMode(Mode mode) {
    mode_ = mode;
    picked_ = -1;
    drag_ = Drag::None;
    markUp_ = false;
    drawing_ = false;
    marks_.clear();
    undone_.clear();
    repaintBrushes();
    hovered_ = pointer_ ? windowAt(*pointer_) : -1;
    requestRedraw();
}

void CaptureOverlay::cycleDelay() {
    static constexpr int steps[] = {0, 3, 5, 10};
    int next = steps[0];
    for (std::size_t i = 0; i < std::size(steps); ++i)
        if (steps[i] == delay_) next = steps[(i + 1) % std::size(steps)];
    delay_ = next;
    Settings::get().set("captureDelay", delay_);
    requestRedraw();
}

void CaptureOverlay::toggleCopy() {
    copy_ = !copy_;
    if (!copy_ && !save_) save_ = true;  // it has to go somewhere
    Settings::get().set("captureCopy", copy_ ? 1 : 0);
    Settings::get().set("captureSave", save_ ? 1 : 0);
    requestRedraw();
}

void CaptureOverlay::toggleKind() {
    record_ = !record_;
    ui_.leave();
    requestRedraw();
}

void CaptureOverlay::toggleSave() {
    save_ = !save_;
    if (!copy_ && !save_) copy_ = true;
    Settings::get().set("captureCopy", copy_ ? 1 : 0);
    Settings::get().set("captureSave", save_ ? 1 : 0);
    requestRedraw();
}

Rect CaptureOverlay::clamped(Rect rect) const {
    const float w = static_cast<float>(width_), h = static_cast<float>(height_);
    const float x0 = std::clamp(rect.x, 0.0f, w), y0 = std::clamp(rect.y, 0.0f, h);
    const float x1 = std::clamp(rect.x + rect.width, 0.0f, w), y1 = std::clamp(rect.y + rect.height, 0.0f, h);
    return {x0, y0, x1 - x0, y1 - y0};
}

bool CaptureOverlay::hasArea() const {
    switch (mode_) {
        case Mode::Region: return hasSelection_ && selection_.width >= minimumSide && selection_.height >= minimumSide;
        case Mode::Window: return picked_ >= 0 || hovered_ >= 0;
        case Mode::Screen: return width_ > 0 && height_ > 0;
    }
    return false;
}

Rect CaptureOverlay::area() const {
    switch (mode_) {
        case Mode::Region: return selection_;
        case Mode::Window: {
            const int index = picked_ >= 0 ? picked_ : hovered_;
            return index >= 0 ? clamped(windows_[static_cast<std::size_t>(index)].rect) : Rect{0, 0, 0, 0};
        }
        case Mode::Screen: break;
    }
    return {0, 0, static_cast<float>(width_), static_cast<float>(height_)};
}

int CaptureOverlay::windowAt(const Point& at) const {
    for (std::size_t i = 0; i < windows_.size(); ++i) {
        const Rect& r = windows_[i].rect;
        if (at.x >= r.x && at.x < r.x + r.width && at.y >= r.y && at.y < r.y + r.height) return static_cast<int>(i);
    }
    return -1;
}

int CaptureOverlay::edgesAt(const Point& at) const {
    if (!hasSelection_) return 0;
    const Rect& r = selection_;
    if (at.x < r.x - grabDistance || at.x > r.x + r.width + grabDistance || at.y < r.y - grabDistance ||
        at.y > r.y + r.height + grabDistance)
        return 0;
    int edges = 0;
    if (std::abs(at.x - r.x) <= grabDistance) edges |= edgeLeft;
    if (std::abs(at.x - (r.x + r.width)) <= grabDistance) edges |= edgeRight;
    if (std::abs(at.y - r.y) <= grabDistance) edges |= edgeTop;
    if (std::abs(at.y - (r.y + r.height)) <= grabDistance) edges |= edgeBottom;
    return edges;
}

void CaptureOverlay::say(const std::string& note) {
    note_ = note;
    noteUntil_ = Clock::now() + 1800ms;
    requestRedraw();
}

bool CaptureOverlay::stops() const { return record_ && app_.recording(); }

void CaptureOverlay::go(bool ocr, bool scroll) {
    if (!open_) return;
    if (stops()) {
        // There is one recording at a time, so no area is needed.
        close();
        app_.stopRecording();
        return;
    }
    if (!hasArea()) {
        say(mode_ == Mode::Window ? "Point at a window first" : "Drag to select an area first");
        return;
    }
    Request request;
    request.area = area();
    request.surfaceWidth = static_cast<float>(width_);
    request.surfaceHeight = static_cast<float>(height_);
    request.copy = copy_;
    request.save = save_;
    request.delay = delay_;
    request.record = record_;
    request.audioDesktop = audioDesktop_;
    request.audioMic = audioMic_;
    request.marks = marks_;
    request.ocr = ocr;
    request.scroll = scroll;
    request_ = request;
    close();
}

void CaptureOverlay::toggleMark() {
    if (record_) return;
    if (markUp_) {
        markUp_ = false;
        drawing_ = false;
    } else {
        if (mode_ == Mode::Window && picked_ < 0) picked_ = hovered_;
        if (!hasArea()) {
            say(mode_ == Mode::Window ? "Click a window first" : "Drag to select an area first");
            return;
        }
        markUp_ = true;
    }
    ui_.leave();
    requestRedraw();
}

void CaptureOverlay::undoMark() {
    if (drawing_ || marks_.empty()) return;
    const bool brush = captureMarkBrush(marks_.back().tool);
    undone_.push_back(std::move(marks_.back()));
    marks_.pop_back();
    if (brush) repaintBrushes();
    requestRedraw();
}

void CaptureOverlay::redoMark() {
    if (drawing_ || undone_.empty()) return;
    const bool brush = captureMarkBrush(undone_.back().tool);
    marks_.push_back(std::move(undone_.back()));
    undone_.pop_back();
    if (brush) repaintBrushes();
    requestRedraw();
}

bool CaptureOverlay::canBrush() const {
    return frozen_ && width_ > 0 && !frozen_->dma &&
           frozen_->pixels.size() >= static_cast<std::size_t>(frozen_->size) *
                                          static_cast<std::size_t>(frozen_->height ? frozen_->height : frozen_->size) * 4;
}

void CaptureOverlay::chooseTool(int tool) {
    if (captureMarkBrush(tool) && !canBrush()) {
        say("This picture cannot be blurred");
        return;
    }
    markTool_ = std::clamp(tool, 0, captureMarkTools - 1);
    requestRedraw();
}

void CaptureOverlay::chooseSize(int size) {
    if (!captureMarkSized(markTool_)) return;
    markSizes_[markTool_] = std::clamp(size, 0, captureMarkSizes - 1);
    requestRedraw();
}

void CaptureOverlay::repaintBrushes() {
    if (!shot::anyBrush(marks_) || !canBrush()) {
        shown_.reset();
        brushes_.reset();
        return;
    }
    const float scale = static_cast<float>(frozen_->size) / static_cast<float>(width_);
    if (!brushes_)
        brushes_ = std::make_unique<shot::Brushes>(frozen_->pixels, frozen_->size, frozen_->height ? frozen_->height : frozen_->size, scale);
    if (!shown_) {
        shown_ = std::make_shared<Image>(*frozen_);
        shown_->id = newImageId();  // a texture of its own; changes after this are new versions of it
        shown_->version = 0;
    } else {
        shown_->pixels = frozen_->pixels;
        ++shown_->version;
    }
    brushes_->paintAll(marks_, shown_->pixels);
}

// A point of the mark being drawn: kept inside the area.
void CaptureOverlay::markPoint(const Point& at) {
    if (!drawing_ || marks_.empty()) return;
    const Rect a = area();
    const std::pair<float, float> p{std::clamp(at.x, a.x, a.x + a.width), std::clamp(at.y, a.y, a.y + a.height)};
    CaptureMark& mark = marks_.back();
    if (mark.tool == CaptureMark::Pen || captureMarkBrush(mark.tool)) {
        const auto last = mark.points.back();
        if (std::hypot(p.first - last.first, p.second - last.second) < 1.5f) return;
        mark.points.push_back(p);
        if (captureMarkBrush(mark.tool) && brushes_ && shown_) {
            brushes_->paintEnd(mark, shown_->pixels);
            ++shown_->version;
        }
    } else {
        mark.points.resize(2, p);
        mark.points[1] = p;
    }
    requestRedraw();
}

void CaptureOverlay::finishMark() {
    if (!drawing_) return;
    drawing_ = false;
    if (marks_.empty()) return;
    const CaptureMark& mark = marks_.back();
    // A click without a drag leaves nothing for the shapes (a pen or a brush makes a dot).
    if (mark.tool != CaptureMark::Pen && !captureMarkBrush(mark.tool) &&
        (mark.points.size() < 2 || std::hypot(mark.points[1].first - mark.points[0].first,
                                               mark.points[1].second - mark.points[0].second) < 3))
        marks_.pop_back();
    requestRedraw();
}

void CaptureOverlay::openRecents() {
    recentsOpen_ = !recentsOpen_;
    if (recentsOpen_) recents_ = shot::recent(6);
    requestRedraw();
}

void CaptureOverlay::activate(const Control& clicked) {
    switch (clicked.kind) {
        case ControlKind::CaptureMode:
            setMode(clicked.id == "window" ? Mode::Window : clicked.id == "screen" ? Mode::Screen : Mode::Region);
            break;
        case ControlKind::CaptureDelay: cycleDelay(); break;
        case ControlKind::CaptureCopy: toggleCopy(); break;
        case ControlKind::CaptureSave: toggleSave(); break;
        case ControlKind::CaptureKind: toggleKind(); break;
        case ControlKind::CaptureMark: toggleMark(); break;
        case ControlKind::CaptureOcr: go(true); break;
        case ControlKind::CaptureScroll: go(false, true); break;
        case ControlKind::MarkTool:
            chooseTool(clicked.id == "arrow"       ? CaptureMark::Arrow
                       : clicked.id == "box"       ? CaptureMark::Box
                       : clicked.id == "highlight" ? CaptureMark::Highlight
                       : clicked.id == "blur"      ? CaptureMark::Blur
                       : clicked.id == "pixelate"  ? CaptureMark::Pixelate
                                                   : CaptureMark::Pen);
            break;
        case ControlKind::MarkSize: chooseSize(std::atoi(clicked.id.c_str())); break;
        case ControlKind::MarkColor:
            markColor_ = std::clamp(std::atoi(clicked.id.c_str()), 0, captureMarkColorCount - 1);
            requestRedraw();
            break;
        case ControlKind::MarkUndo: undoMark(); break;
        case ControlKind::MarkRedo: redoMark(); break;
        case ControlKind::CaptureAudioDesktop:
            audioDesktop_ = !audioDesktop_;
            Settings::get().set("captureAudioDesktop", audioDesktop_ ? 1 : 0);
            requestRedraw();
            break;
        case ControlKind::CaptureAudioMic:
            audioMic_ = !audioMic_;
            Settings::get().set("captureAudioMic", audioMic_ ? 1 : 0);
            requestRedraw();
            break;
        case ControlKind::CaptureGo: go(); break;
        case ControlKind::CaptureRecents: openRecents(); break;
        case ControlKind::CaptureRecent:
        case ControlKind::CaptureRecentOpen:
        case ControlKind::CaptureRecentCopy:
        case ControlKind::CaptureRecentFolder:
        case ControlKind::CaptureRecentDelete: recentAction(clicked); break;
        default: break;
    }
}

void CaptureOverlay::recentAction(const Control& clicked) {
    const int index = std::atoi(clicked.id.c_str());
    if (index < 0 || index >= static_cast<int>(recents_.size())) return;
    const shot::Recent item = recents_[static_cast<std::size_t>(index)];
    switch (clicked.kind) {
        case ControlKind::CaptureRecent:
        case ControlKind::CaptureRecentOpen:
            launchCommand({"xdg-open", item.path});
            close();
            break;
        case ControlKind::CaptureRecentCopy:
            if (!item.video) launchCommand({"sh", "-c", "wl-copy --type image/png < \"$1\"", "sh", item.path});
            say(item.video ? "Only pictures can be copied" : "Copied");
            break;
        case ControlKind::CaptureRecentFolder:
            App::openFolder(fs::path(item.path).parent_path().string());
            close();
            break;
        case ControlKind::CaptureRecentDelete: {
            std::error_code code;
            fs::remove(item.path, code);
            recents_ = shot::recent(6);
            ui_.leave();
            requestRedraw();
            break;
        }
        default: break;
    }
}

void CaptureOverlay::typed(const KeyPress& press) {
    if (!open_) return;
    switch (press.kind) {
        case KeyPress::Kind::Enter: go(); break;
        case KeyPress::Kind::Text:
            if (press.text == "1") setMode(Mode::Region);
            else if (press.text == "2") setMode(Mode::Window);
            else if (press.text == "3") setMode(Mode::Screen);
            else if (press.text == "d" || press.text == "D") cycleDelay();
            else if (press.text == "r" || press.text == "R") toggleKind();
            else if (press.text == "m" || press.text == "M") toggleMark();
            else if (press.text == "t" || press.text == "T") go(true);
            else if (!record_ && (press.text == "s" || press.text == "S")) go(false, true);
            else if (press.text == "u" || press.text == "U" || press.text == "z" || press.text == "Z") undoMark();
            else if (markUp_ && (press.text == "p" || press.text == "P")) chooseTool(CaptureMark::Pen);
            else if (markUp_ && (press.text == "a" || press.text == "A")) chooseTool(CaptureMark::Arrow);
            else if (markUp_ && (press.text == "b" || press.text == "B")) chooseTool(CaptureMark::Box);
            else if (markUp_ && (press.text == "h" || press.text == "H")) chooseTool(CaptureMark::Highlight);
            else if (markUp_ && (press.text == "l" || press.text == "L")) chooseTool(CaptureMark::Blur);
            else if (markUp_ && (press.text == "x" || press.text == "X")) chooseTool(CaptureMark::Pixelate);
            else if (markUp_ && press.text == "[") chooseSize(markSizes_[markTool_] - 1);
            else if (markUp_ && press.text == "]") chooseSize(markSizes_[markTool_] + 1);
            break;
        case KeyPress::Kind::Shortcut:
            // Ctrl+Z undoes, Ctrl+Shift+Z and Ctrl+Y redo.
            if (press.text == "z") {
                if (press.shift) redoMark();
                else undoMark();
            } else if (press.text == "y") {
                redoMark();
            }
            break;
        default: break;
    }
}

int CaptureOverlay::timeout() const {
    if (note_.empty()) return -1;
    return std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(noteUntil_ - Clock::now()).count()));
}

void CaptureOverlay::tick() {
    if (!note_.empty() && Clock::now() >= noteUntil_) {
        note_.clear();
        requestRedraw();
    }
}

// ---- Pointer ------------------------------------------------------------------------

bool CaptureOverlay::pointerMoved(float x, float y) {
    pointer_ = Point{x, y};
    const Control control = scene_.controlAt(x, y);
    bool changed = false;
    if (drawing_) {
        markPoint(*pointer_);
        return true;
    }
    if (markUp_) changed = true;  // the brush under the pointer follows it
    if (drag_ != Drag::None) {
        const float dx = x - dragFrom_.x, dy = y - dragFrom_.y;
        switch (drag_) {
            case Drag::Create: {
                const float x0 = std::min(dragFrom_.x, x), x1 = std::max(dragFrom_.x, x);
                const float y0 = std::min(dragFrom_.y, y), y1 = std::max(dragFrom_.y, y);
                selection_ = clamped({x0, y0, x1 - x0, y1 - y0});
                hasSelection_ = true;
                break;
            }
            case Drag::Move: {
                Rect moved = dragStart_;
                moved.x = std::clamp(dragStart_.x + dx, 0.0f, std::max(0.0f, static_cast<float>(width_) - moved.width));
                moved.y = std::clamp(dragStart_.y + dy, 0.0f, std::max(0.0f, static_cast<float>(height_) - moved.height));
                selection_ = moved;
                break;
            }
            case Drag::Resize: {
                float left = dragStart_.x, right = dragStart_.x + dragStart_.width;
                float top = dragStart_.y, bottom = dragStart_.y + dragStart_.height;
                if (dragEdges_ & edgeLeft) left += dx;
                if (dragEdges_ & edgeRight) right += dx;
                if (dragEdges_ & edgeTop) top += dy;
                if (dragEdges_ & edgeBottom) bottom += dy;
                selection_ = clamped({std::min(left, right), std::min(top, bottom), std::abs(right - left), std::abs(bottom - top)});
                break;
            }
            case Drag::None: break;
        }
        requestRedraw();
        return true;
    }
    if (control != ui_.hovered()) {
        ui_.hover(control);
        changed = true;
    }
    if (mode_ == Mode::Window && !markUp_ && control.kind == ControlKind::None) {
        const int under = windowAt(*pointer_);
        if (under != hovered_) {
            hovered_ = under;
            changed = true;
        }
    } else if (mode_ == Mode::Window && !markUp_ && hovered_ != -1 && control.kind != ControlKind::None) {
        // Over the bar: the window stays marked only if it was clicked.
        hovered_ = -1;
        changed = true;
    }
    if (changed) requestRedraw();
    return changed;
}

void CaptureOverlay::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    if (mode_ == Mode::Window && !markUp_) hovered_ = -1;
    requestRedraw();
}

void CaptureOverlay::pointerButton(bool pressed) {
    if (!open_) return;
    const Point at = pointer_.value_or(Point{0, 0});
    if (pressed) {
        const Control under = ui_.hovered();
        pressedOnPicture_ = under.kind == ControlKind::None;
        ui_.press();
        if (!pressedOnPicture_) return;
        if (recentsOpen_) {
            recentsOpen_ = false;  // a click on the picture puts the list away
            pressedOnPicture_ = false;
            requestRedraw();
            return;
        }
        if (markUp_) {
            // Drawing: only inside the area, which stays as it is.
            const Rect a = area();
            if (at.x >= a.x && at.x <= a.x + a.width && at.y >= a.y && at.y <= a.y + a.height) {
                drawing_ = true;
                CaptureMark mark;
                mark.tool = markTool_;
                mark.color = markColor_;
                mark.size = markSizes_[markTool_];
                mark.points.push_back({at.x, at.y});
                marks_.push_back(std::move(mark));
                undone_.clear();  // a new mark ends the redo line
                if (captureMarkBrush(markTool_)) {
                    if (!shown_) {
                        repaintBrushes();
                    } else if (brushes_) {
                        brushes_->paintEnd(marks_.back(), shown_->pixels);
                        ++shown_->version;
                    }
                }
                requestRedraw();
            }
            pressedOnPicture_ = false;
            return;
        }
        if (mode_ == Mode::Region) {
            const int edges = edgesAt(at);
            dragFrom_ = at;
            dragStart_ = selection_;
            if (edges != 0) {
                drag_ = Drag::Resize;
                dragEdges_ = edges;
            } else if (hasSelection_ && at.x >= selection_.x && at.x <= selection_.x + selection_.width &&
                       at.y >= selection_.y && at.y <= selection_.y + selection_.height) {
                drag_ = Drag::Move;
            } else {
                drag_ = Drag::Create;
                selection_ = {at.x, at.y, 0, 0};
                hasSelection_ = true;
            }
        }
    } else {
        const Control hovered = ui_.hovered();
        const Control clicked = ui_.release();
        if (drawing_) {
            finishMark();
        } else if (drag_ != Drag::None) {
            drag_ = Drag::None;
            if (selection_.width < minimumSide || selection_.height < minimumSide) hasSelection_ = false;
        } else if (clicked.kind != ControlKind::None) {
            activate(clicked);
        } else if (pressedOnPicture_ && hovered.kind == ControlKind::None) {
            const auto now = Clock::now();
            if (mode_ == Mode::Window) {
                const int under = windowAt(at);
                if (under >= 0) {
                    const bool again = under == lastClickWindow_ && now - lastClick_ < 450ms;
                    picked_ = under;
                    lastClickWindow_ = under;
                    lastClick_ = now;
                    if (again && !stops()) go();
                }
            } else if (mode_ == Mode::Screen) {
                const bool again = lastClickWindow_ == -1 && now - lastClick_ < 450ms;
                lastClickWindow_ = -1;
                lastClick_ = now;
                if (again && !stops()) go();
            }
        }
        pressedOnPicture_ = false;
    }
    requestRedraw();
}

// ---- Drawing ------------------------------------------------------------------------

void CaptureOverlay::advanceAnimations() {
    const auto now = Clock::now();
    if (animating_) {
        const float elapsed = std::chrono::duration<float>(now - lastFrame_).count();
        const float seconds = std::min(elapsed, 0.05f) * theme::motionSpeed;
        ui_.advance(seconds);
        present_.step(seconds);
    }
    lastFrame_ = now;
}

CaptureState CaptureOverlay::gather() {
    CaptureState state;
    state.present = present_.value();
    state.mode = mode_ == Mode::Region ? "region" : mode_ == Mode::Window ? "window" : "screen";
    state.delay = delay_;
    state.copy = copy_;
    state.save = save_;
    state.record = record_;
    state.recording = app_.recording();
    state.markUp = markUp_;
    state.markTool = markTool_;
    state.markColor = markColor_;
    state.markSize = markSizes_[markTool_];
    if (markUp_ && pointer_ && !recentsOpen_ && (drawing_ || ui_.hovered().kind == ControlKind::None)) {
        const Rect a = area();
        if (pointer_->x >= a.x && pointer_->x <= a.x + a.width && pointer_->y >= a.y && pointer_->y <= a.y + a.height) {
            state.brush = true;
            state.brushX = pointer_->x;
            state.brushY = pointer_->y;
        }
    }
    state.marks = marks_;
    state.canRedo = !undone_.empty();
    state.audioDesktop = audioDesktop_;
    state.audioMic = audioMic_;
    state.note = note_;
    const bool any = (mode_ == Mode::Region && hasSelection_) || (mode_ == Mode::Window && (picked_ >= 0 || hovered_ >= 0)) ||
                     mode_ == Mode::Screen;
    if (any) {
        state.hasSelection = true;
        state.selection = area();
        const float scale = frozen_ && width_ > 0 ? static_cast<float>(frozen_->size) / static_cast<float>(width_) : 1.0f;
        state.areaWidth = state.selection.width * scale;
        state.areaHeight = state.selection.height * scale;
        state.handles = mode_ == Mode::Region && drag_ != Drag::Create;
        if (mode_ == Mode::Window) {
            const int index = picked_ >= 0 ? picked_ : hovered_;
            state.windowTitle = windows_[static_cast<std::size_t>(index)].title;
        }
    }
    if (stops() && state.note.empty()) state.note = "A recording is running";
    else if (mode_ == Mode::Region && !hasSelection_ && state.note.empty()) state.note = "Drag to select an area";
    state.recentsOpen = recentsOpen_;
    if (recentsOpen_) {
        for (const shot::Recent& item : recents_) {
            CaptureRecent entry;
            entry.name = item.name;
            // "Screenshot_2026-12-05_20-35-03.png" reads better as "2026-12-05 20:35:03".
            if (entry.name.starts_with("Screenshot_") && entry.name.size() >= 11 + 19) {
                std::string when = entry.name.substr(11, 19);
                when[10] = ' ';
                for (std::size_t i = 11; i < when.size(); ++i)
                    if (when[i] == '-') when[i] = ':';
                entry.name = when;
            }
            entry.video = item.video;
            if (!item.video) entry.thumbnail = app_.art().get("whole:file://" + item.path);
            state.recents.push_back(std::move(entry));
        }
        const Control hovered = ui_.hovered();
        if (hovered.kind >= ControlKind::CaptureRecent && hovered.kind <= ControlKind::CaptureRecentDelete)
            state.hoveredRecent = std::atoi(hovered.id.c_str());
    }
    return state;
}

void CaptureOverlay::draw() {
    if (width_ <= 0 || height_ <= 0) return;

    const int bufferWidth = static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    const int bufferHeight = static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);
    if (viewport_) {
        wp_viewport_set_destination(viewport_, width_, height_);
    } else {
        wl_surface_set_buffer_scale(surface_, static_cast<int>(scale120_ / 120));
    }
    if (!window_) {
        window_ = wl_egl_window_create(surface_, bufferWidth, bufferHeight);
        if (!window_) throw std::runtime_error("wl_egl_window_create failed");
        eglSurface_ = app_.egl().createSurface(window_);
    } else {
        wl_egl_window_resize(window_, bufferWidth, bufferHeight, 0, 0);
    }
    app_.egl().makeCurrent(eglSurface_);

    static const wl_callback_listener frameListener = {.done = onFrame};
    if (frame_) wl_callback_destroy(frame_);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    dirty_ = false;

    advanceAnimations();
    const CaptureState state = gather();
    scene_ = layoutCapture(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    if (pointer_ && drag_ == Drag::None) {
        const Control under = scene_.controlAt(pointer_->x, pointer_->y);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    animating_ = ui_.moving() || !present_.resting();

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    const Rect whole{0, 0, static_cast<float>(width_), static_cast<float>(height_)};
    if (shown_) renderer.picture(whole, 0.0f, *shown_, std::clamp(state.present, 0.0f, 1.0f), false);
    else if (frozen_) renderer.picture(whole, 0.0f, *frozen_, std::clamp(state.present, 0.0f, 1.0f), false);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void CaptureOverlay::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void CaptureOverlay::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                                 std::uint32_t width, std::uint32_t height) {
    auto& overlay = *static_cast<CaptureOverlay*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    overlay.width_ = width ? static_cast<int>(width) : 1920;
    overlay.height_ = height ? static_cast<int>(height) : 1080;
    overlay.animating_ = true;
    overlay.lastFrame_ = Clock::now();
    overlay.draw();
}

void CaptureOverlay::onClosed(void* data, zwlr_layer_surface_v1*) {
    auto& overlay = *static_cast<CaptureOverlay*>(data);
    overlay.open_ = false;
    overlay.present_.jump(0.0f);
    overlay.present_.setTarget(0.0f);
    overlay.drawn_ = true;
}

void CaptureOverlay::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& overlay = *static_cast<CaptureOverlay*>(data);
    if (!overlay.fractionalScale_) overlay.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void CaptureOverlay::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<CaptureOverlay*>(data)->setScale(scale120);
}

void CaptureOverlay::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& overlay = *static_cast<CaptureOverlay*>(data);
    wl_callback_destroy(callback);
    overlay.frame_ = nullptr;
    if (overlay.dirty_) overlay.draw();
}
