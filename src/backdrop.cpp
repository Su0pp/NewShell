#include "backdrop.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <fstream>
#include <numeric>
#include <filesystem>
#include <system_error>

namespace {

constexpr int workWidth = 960;  // wide enough for a blurred picture stretched to any screen
constexpr std::uintmax_t maxBytes = 200ull * 1024 * 1024;

struct Wanted {
    int width, height;  // the shape, as a ratio
    int sourceWidth = 0, sourceHeight = 0;
};

void onSize(GdkPixbufLoader* loader, int width, int height, gpointer user) {
    auto& wanted = *static_cast<Wanted*>(user);
    wanted.sourceWidth = width;
    wanted.sourceHeight = height;
    if (width <= 0 || height <= 0 || static_cast<long long>(width) * height > 400'000'000LL) {
        gdk_pixbuf_loader_set_size(loader, 0, 0);
        return;
    }
    // Large enough to cover workWidth wide by the shape's height.
    const double targetHeight = static_cast<double>(workWidth) * wanted.height / wanted.width;
    const double scale = std::max(workWidth / static_cast<double>(width), targetHeight / height);
    if (scale < 1.0)
        gdk_pixbuf_loader_set_size(loader, std::max(1, static_cast<int>(width * scale + 0.99)),
                                   std::max(1, static_cast<int>(height * scale + 0.99)));
}

// A box blur over rows (or columns, with the strides swapped), edges clamped.
void boxBlur(std::vector<unsigned char>& pixels, int width, int height, int radius, bool rows) {
    const int length = rows ? width : height;
    const int lines = rows ? height : width;
    const std::size_t step = rows ? 4 : static_cast<std::size_t>(width) * 4;
    const std::size_t lineStep = rows ? static_cast<std::size_t>(width) * 4 : 4;
    std::vector<unsigned char> line(static_cast<std::size_t>(length) * 4);
    const int span = 2 * radius + 1;
    for (int l = 0; l < lines; ++l) {
        unsigned char* base = pixels.data() + static_cast<std::size_t>(l) * lineStep;
        for (int i = 0; i < length; ++i)
            for (int c = 0; c < 4; ++c) line[static_cast<std::size_t>(i) * 4 + c] = base[i * step + c];
        for (int c = 0; c < 4; ++c) {
            long sum = 0;
            for (int i = -radius; i <= radius; ++i)
                sum += line[static_cast<std::size_t>(std::clamp(i, 0, length - 1)) * 4 + c];
            for (int i = 0; i < length; ++i) {
                base[i * step + c] = static_cast<unsigned char>(sum / span);
                sum += line[static_cast<std::size_t>(std::min(i + radius + 1, length - 1)) * 4 + c];
                sum -= line[static_cast<std::size_t>(std::max(i - radius, 0)) * 4 + c];
            }
        }
    }
}

std::shared_ptr<const Image> make(const std::string& path, int shapeWidth, int shapeHeight, int screenWidth) {
    std::error_code error;
    const auto length = std::filesystem::file_size(path, error);
    if (error || length == 0 || length > maxBytes) return nullptr;
    std::vector<unsigned char> bytes(length);
    {
        std::ifstream file(path, std::ios::binary);
        if (!file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length)))
            return nullptr;
    }
    Wanted wanted{std::max(shapeWidth, 1), std::max(shapeHeight, 1)};
    GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(onSize), &wanted);
    const bool written = gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr);
    const bool closed = gdk_pixbuf_loader_close(loader, nullptr);
    GdkPixbuf* pixbuf = written && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;
    std::shared_ptr<Image> result;
    if (pixbuf && gdk_pixbuf_get_bits_per_sample(pixbuf) == 8) {
        const int width = gdk_pixbuf_get_width(pixbuf);
        const int height = gdk_pixbuf_get_height(pixbuf);
        const int channels = gdk_pixbuf_get_n_channels(pixbuf);
        const int stride = gdk_pixbuf_get_rowstride(pixbuf);
        const guchar* source = gdk_pixbuf_read_pixels(pixbuf);
        if (width > 0 && height > 0 && (channels == 3 || channels == 4)) {
            // The largest area of the monitor's shape, from the middle.
            int cutWidth = width;
            int cutHeight = static_cast<int>(static_cast<long long>(width) * wanted.height / wanted.width);
            if (cutHeight > height) {
                cutHeight = height;
                cutWidth = static_cast<int>(static_cast<long long>(height) * wanted.width / wanted.height);
            }
            cutWidth = std::max(cutWidth, 1);
            cutHeight = std::max(cutHeight, 1);
            result = std::make_shared<Image>();
            result->id = newImageId();
            result->size = cutWidth;
            result->height = cutHeight;
            result->pixels.resize(static_cast<std::size_t>(cutWidth) * cutHeight * 4);
            unsigned char* out = result->pixels.data();
            for (int y = 0; y < cutHeight; ++y) {
                const guchar* in = source + static_cast<std::size_t>((height - cutHeight) / 2 + y) * stride +
                                   static_cast<std::size_t>((width - cutWidth) / 2) * channels;
                for (int x = 0; x < cutWidth; ++x, in += channels, out += 4) {
                    out[0] = in[0];
                    out[1] = in[1];
                    out[2] = in[2];
                    out[3] = 255;
                }
            }
        }
    }
    g_object_unref(loader);
    if (!result) return nullptr;
    // bar-new blurs by 64 px, which is a gaussian of about 21 px on the screen's own pixels
    // (measured from its screenshots); this picture is smaller than the screen, so the blur
    // is scaled to match. Three passes of a box blur come close to a gaussian one.
    const double sigma = 21.0 * result->size / std::max(screenWidth, 1);
    const int radius = std::max(1, static_cast<int>(std::lround((std::sqrt(4 * sigma * sigma + 1) - 1) / 2)));
    for (int pass = 0; pass < 3; ++pass) {
        boxBlur(result->pixels, result->size, result->height, radius, true);
        boxBlur(result->pixels, result->size, result->height, radius, false);
    }
    // And the same dimming: brightness -0.12 and saturation -0.1 (the dark layer over it is drawn
    // by the lock itself).
    for (std::size_t i = 0; i + 3 < result->pixels.size(); i += 4) {
        float rgb[3];
        for (int c = 0; c < 3; ++c) rgb[c] = result->pixels[i + c] - 0.12f * 255.0f;
        const float gray = 0.2126f * rgb[0] + 0.7152f * rgb[1] + 0.0722f * rgb[2];
        for (int c = 0; c < 3; ++c)
            result->pixels[i + c] =
                static_cast<unsigned char>(std::clamp(gray + 0.9f * (rgb[c] - gray) + 0.5f, 0.0f, 255.0f));
    }
    return result;
}

}  // namespace

Backdrops::Backdrops() {
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    thread_ = std::thread([this] { work(); });
}

Backdrops::~Backdrops() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    thread_.join();
    close(event_);
}

std::shared_ptr<const Image> Backdrops::get(const std::string& path, int width, int height) {
    if (path.empty() || width <= 0 || height <= 0) return nullptr;
    // Monitors of one shape share a picture.
    const int divisor = std::max(1, std::gcd(width, height));
    const int shapeWidth = width / divisor, shapeHeight = height / divisor;
    // The blur depends on the screen's width, so only monitors of one size share a picture.
    const std::string key = path + '\n' + std::to_string(shapeWidth) + 'x' + std::to_string(shapeHeight) + '@' +
                            std::to_string(width);
    if (const auto found = done_.find(key); found != done_.end()) return found->second;
    if (!asked_[key]) {
        asked_[key] = true;
        {
            const std::lock_guard lock(mutex_);
            jobs_.push_back({key, path, shapeWidth, shapeHeight, width});
        }
        wake_.notify_one();
    }
    return nullptr;
}

bool Backdrops::collect() {
    std::uint64_t counter = 0;
    if (read(event_, &counter, sizeof counter) < 0) return false;
    std::deque<std::pair<std::string, std::shared_ptr<const Image>>> done;
    {
        const std::lock_guard lock(mutex_);
        done.swap(finished_);
    }
    for (auto& [key, image] : done) done_[key] = std::move(image);
    return !done.empty();
}

void Backdrops::work() {
    while (true) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !jobs_.empty(); });
            if (stopping_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        auto image = make(job.path, job.width, job.height, job.screenWidth);
        {
            const std::lock_guard lock(mutex_);
            finished_.emplace_back(job.key, std::move(image));
        }
        const std::uint64_t one = 1;
        if (write(event_, &one, sizeof one) < 0) {}
    }
}
