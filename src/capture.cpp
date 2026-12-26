#include "capture.hpp"

#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <stdexcept>
#include <utility>

#include "art.hpp"

namespace {

using namespace std::chrono_literals;

// wl_shm_format values, spelled out: the picture formats come as 32-bit words in the
// machine's byte order.
constexpr std::uint32_t formatArgb8888 = 0;
constexpr std::uint32_t formatXrgb8888 = 1;
constexpr std::uint32_t formatXbgr8888 = 0x34324258;
constexpr std::uint32_t formatAbgr8888 = 0x34324241;
constexpr std::uint32_t formatXrgb2101010 = 0x30335258;
constexpr std::uint32_t formatXbgr2101010 = 0x30334258;
constexpr std::uint32_t formatArgb2101010 = 0x30335241;
constexpr std::uint32_t formatAbgr2101010 = 0x30334241;

constexpr int maxSide = 16384;
constexpr std::size_t maxParallel = 4;  // captures asked of the compositor at once
constexpr std::size_t maxBytes = std::size_t{512} << 20;
constexpr auto windowDeadline = 2s;

struct Pixel {
    int r, g, b, a;
};

Pixel decode(std::uint32_t word, std::uint32_t format) {
    switch (format) {
        case formatArgb8888: return {int(word >> 16 & 255), int(word >> 8 & 255), int(word & 255), int(word >> 24)};
        case formatXrgb8888: return {int(word >> 16 & 255), int(word >> 8 & 255), int(word & 255), 255};
        case formatAbgr8888: return {int(word & 255), int(word >> 8 & 255), int(word >> 16 & 255), int(word >> 24)};
        case formatXbgr8888: return {int(word & 255), int(word >> 8 & 255), int(word >> 16 & 255), 255};
        case formatArgb2101010:
            return {int(word >> 22 & 255), int(word >> 12 & 255), int(word >> 2 & 255), int(word >> 30) * 85};
        case formatXrgb2101010: return {int(word >> 22 & 255), int(word >> 12 & 255), int(word >> 2 & 255), 255};
        case formatAbgr2101010:
            return {int(word >> 2 & 255), int(word >> 12 & 255), int(word >> 22 & 255), int(word >> 30) * 85};
        default: return {int(word >> 2 & 255), int(word >> 12 & 255), int(word >> 22 & 255), 255};  // XBGR2101010
    }
}

}  // namespace

namespace capture {

bool supported(std::uint32_t format) {
    switch (format) {
        case formatArgb8888:
        case formatXrgb8888:
        case formatXbgr8888:
        case formatAbgr8888:
        case formatXrgb2101010:
        case formatXbgr2101010:
        case formatArgb2101010:
        case formatAbgr2101010: return true;
        default: return false;
    }
}

std::shared_ptr<Image> toImage(const std::uint8_t* data, int width, int height, int stride,
                               std::uint32_t format, bool flipped, int maxEdge, std::uint64_t id,
                               std::uint64_t version) {
    if (!data || !supported(format) || width <= 0 || height <= 0 || width > maxSide || height > maxSide ||
        stride < width * 4 || maxEdge <= 0)
        return nullptr;
    const int longer = std::max(width, height);
    const int factor = std::max(1, (longer + maxEdge - 1) / maxEdge);
    const int outWidth = std::max(1, width / factor);
    const int outHeight = std::max(1, height / factor);
    // At most three samples across each block: enough to look smooth at thumbnail size, and
    // cheap even for a window as large as the screen.
    const int samples = std::min(factor, 3);

    auto image = std::make_shared<Image>();
    image->id = id ? id : newImageId();
    image->version = version;
    image->size = outWidth;
    image->height = outHeight == outWidth ? 0 : outHeight;
    image->pixels.resize(static_cast<std::size_t>(outWidth) * static_cast<std::size_t>(outHeight) * 4);
    unsigned char* out = image->pixels.data();

    for (int oy = 0; oy < outHeight; ++oy) {
        for (int ox = 0; ox < outWidth; ++ox) {
            int r = 0, g = 0, b = 0, a = 0;
            for (int j = 0; j < samples; ++j) {
                int sy = std::min(height - 1, oy * factor + (2 * j + 1) * factor / (2 * samples));
                if (flipped) sy = height - 1 - sy;
                const std::uint8_t* row = data + static_cast<std::size_t>(sy) * static_cast<std::size_t>(stride);
                for (int i = 0; i < samples; ++i) {
                    const int sx = std::min(width - 1, ox * factor + (2 * i + 1) * factor / (2 * samples));
                    std::uint32_t word;
                    std::copy_n(row + static_cast<std::size_t>(sx) * 4, 4, reinterpret_cast<std::uint8_t*>(&word));
                    const Pixel p = decode(word, format);
                    // Premultiplied as it is summed, so see-through edges do not fringe.
                    r += p.r * p.a / 255;
                    g += p.g * p.a / 255;
                    b += p.b * p.a / 255;
                    a += p.a;
                }
            }
            const int n = samples * samples;
            *out++ = static_cast<unsigned char>(r / n);
            *out++ = static_cast<unsigned char>(g / n);
            *out++ = static_cast<unsigned char>(b / n);
            *out++ = static_cast<unsigned char>(a / n);
        }
    }
    return image;
}

bool cut(const Raw& picture, int x, int y, int width, int height, std::vector<unsigned char>& out) {
    if (!picture.data || !supported(picture.format) || width <= 0 || height <= 0 || x < 0 || y < 0 || x + width > picture.width ||
        y + height > picture.height || picture.stride < picture.width * 4)
        return false;
    out.resize(static_cast<std::size_t>(width) * static_cast<std::size_t>(height) * 4);
    unsigned char* to = out.data();
    for (int row = 0; row < height; ++row) {
        const int from = picture.flipped ? picture.height - 1 - (y + row) : y + row;
        const std::uint8_t* pixel = picture.data + static_cast<std::size_t>(from) * static_cast<std::size_t>(picture.stride) + static_cast<std::size_t>(x) * 4;
        for (int column = 0; column < width; ++column, pixel += 4, to += 4) {
            std::uint32_t word;
            std::copy_n(pixel, 4, reinterpret_cast<std::uint8_t*>(&word));
            const Pixel p = decode(word, picture.format);
            to[0] = static_cast<unsigned char>(p.r);
            to[1] = static_cast<unsigned char>(p.g);
            to[2] = static_cast<unsigned char>(p.b);
            to[3] = 255;
        }
    }
    return true;
}

void blur(Image& image, int radius, int passes) {
    const int width = image.size;
    const int height = image.height ? image.height : image.size;
    if (radius <= 0 || passes <= 0 || width <= 0 || height <= 0) return;
    std::vector<unsigned char> temporary(image.pixels.size());
    // One direction of a box blur along rows (step 4 across) or columns.
    const auto pass = [&](const unsigned char* from, unsigned char* to, int length, int lines, std::size_t along,
                          std::size_t across) {
        const int span = 2 * radius + 1;
        for (int line = 0; line < lines; ++line) {
            const std::size_t base = static_cast<std::size_t>(line) * across;
            for (int channel = 0; channel < 4; ++channel) {
                const auto at = [&](int i) {
                    return static_cast<int>(from[base + static_cast<std::size_t>(std::clamp(i, 0, length - 1)) * along +
                                                 static_cast<std::size_t>(channel)]);
                };
                int sum = 0;
                for (int i = -radius; i <= radius; ++i) sum += at(i);
                for (int i = 0; i < length; ++i) {
                    to[base + static_cast<std::size_t>(i) * along + static_cast<std::size_t>(channel)] =
                        static_cast<unsigned char>(sum / span);
                    sum += at(i + radius + 1) - at(i - radius);
                }
            }
        }
    };
    const std::size_t rowBytes = static_cast<std::size_t>(width) * 4;
    for (int p = 0; p < passes; ++p) {
        pass(image.pixels.data(), temporary.data(), width, height, 4, rowBytes);
        pass(temporary.data(), image.pixels.data(), height, width, rowBytes, 4);
    }
    ++image.version;
}

}  // namespace capture

// ---- Shared memory ------------------------------------------------------------------

ShmBuffer::ShmBuffer(wl_shm* shm, int width, int height, int stride, std::uint32_t format)
    : width_(width), height_(height), stride_(stride), format_(format) {
    if (width <= 0 || height <= 0 || width > maxSide || height > maxSide || stride < width * 4)
        throw std::runtime_error("bad capture size");
    size_ = static_cast<std::size_t>(stride) * static_cast<std::size_t>(height);
    if (size_ > maxBytes) throw std::runtime_error("capture too large");
    const int fd = memfd_create("newshell-capture", MFD_CLOEXEC);
    if (fd < 0) throw std::runtime_error("memfd_create failed");
    if (ftruncate(fd, static_cast<off_t>(size_)) != 0) {
        close(fd);
        throw std::runtime_error("cannot size the capture memory");
    }
    void* mapped = mmap(nullptr, size_, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mapped == MAP_FAILED) {
        close(fd);
        throw std::runtime_error("cannot map the capture memory");
    }
    data_ = static_cast<std::uint8_t*>(mapped);
    wl_shm_pool* pool = wl_shm_create_pool(shm, fd, static_cast<std::int32_t>(size_));
    buffer_ = wl_shm_pool_create_buffer(pool, 0, width, height, stride, format);
    wl_shm_pool_destroy(pool);
    close(fd);
}

ShmBuffer::~ShmBuffer() {
    if (buffer_) wl_buffer_destroy(buffer_);
    if (data_) munmap(data_, size_);
}

void ShmFormats::attach(wl_shm* shm) {
    static const wl_shm_listener listener = {.format = onFormat};
    wl_shm_add_listener(shm, &listener, this);
}

bool ShmFormats::has(std::uint32_t format) const {
    return std::ranges::find(formats_, format) != formats_.end();
}

void ShmFormats::onFormat(void* data, wl_shm*, std::uint32_t format) {
    static_cast<ShmFormats*>(data)->formats_.push_back(format);
}

// ---- Windows ------------------------------------------------------------------------

struct WindowCapture::Active {
    WindowCapture* owner = nullptr;
    hyprland_toplevel_export_frame_v1* frame = nullptr;
    std::string address;
    int maxEdge = 0;
    bool haveBuffer = false;
    bool answered = false;  // the compositor has sent anything about this frame
    std::uint32_t format = 0;
    int width = 0, height = 0, stride = 0;
    bool flipped = false;
    bool haveDma = false;
    std::uint32_t dmaFormat = 0;
    int dmaWidth = 0, dmaHeight = 0;
    std::shared_ptr<DmaBuffer> gpu;
    std::unique_ptr<ShmBuffer> buffer;
    std::chrono::steady_clock::time_point deadline;
};

namespace {
std::map<std::string, std::uint64_t>& imageIds() {
    static std::map<std::string, std::uint64_t> ids;
    return ids;
}
}  // namespace

WindowCapture::WindowCapture(wl_shm* shm, const ShmFormats& formats,
                             hyprland_toplevel_export_manager_v1* manager)
    : shm_(shm), formats_(formats), manager_(manager), worker_([this] { work(); }) {}

WindowCapture::~WindowCapture() {
    cancel();
    {
        const std::lock_guard guard(lock_);
        stop_ = true;
    }
    wake_.notify_all();
    worker_.join();
}

void WindowCapture::work() {
    std::unique_lock guard(lock_);
    while (true) {
        wake_.wait(guard, [&] { return stop_ || !work_.empty(); });
        if (stop_) return;
        Work job = std::move(work_.front());
        work_.pop_front();
        guard.unlock();
        Done done;
        done.result.address = job.address;
        done.result.width = job.width;
        done.result.height = job.height;
        done.result.image = capture::toImage(job.buffer->data(), job.width, job.height, job.stride, job.format,
                                             job.flipped, job.maxEdge, job.id, job.version);
        done.buffer = std::move(job.buffer);
        done.generation = job.generation;
        guard.lock();
        done_.push_back(std::move(done));
        --pending_;
    }
}

// A frame the compositor never said a word about may not exist there at all (Hyprland does not make
// one for a window that has just closed), and destroying an object it does not know is a protocol
// error that ends the connection. Such a frame is only forgotten here; any late event for it is
// ignored by libwayland.
void WindowCapture::dropFrame(Active& frame) {
    if (frame.answered)
        hyprland_toplevel_export_frame_v1_destroy(frame.frame);
    else
        wl_proxy_destroy(reinterpret_cast<wl_proxy*>(frame.frame));
    frame.frame = nullptr;
}

void WindowCapture::request(const std::string& address, int maxEdge) {
    if (!manager_ || !shm_) return;
    if (std::ranges::any_of(active_, [&](const std::unique_ptr<Active>& a) { return a->address == address; })) return;
    if (std::ranges::any_of(queue_, [&](const Job& job) { return job.address == address; })) return;
    queue_.push_back({address, maxEdge});
    startNext();
}

void WindowCapture::cancel() {
    queue_.clear();
    for (const std::unique_ptr<Active>& a : active_)
        if (a->frame) dropFrame(*a);
    active_.clear();
    results_.clear();
    ++generation_;
    const std::lock_guard guard(lock_);
    pending_ -= static_cast<int>(work_.size());
    work_.clear();  // only the main thread may destroy buffers, and this is it
}

void WindowCapture::trim() {
    // Only the pool holds a buffer nobody shows or fills.
    std::erase_if(gpuPool_, [](const std::shared_ptr<DmaBuffer>& buffer) { return buffer.use_count() == 1; });
}

std::vector<WindowCapture::Result> WindowCapture::take() {
    {
        const std::lock_guard guard(lock_);
        for (Done& done : done_) {
            if (done.buffer && pool_.size() < 3) pool_.push_back(std::move(done.buffer));
            if (done.generation == generation_) results_.push_back(std::move(done.result));
        }
        done_.clear();
    }
    return std::exchange(results_, {});
}

int WindowCapture::timeout() const {
    int wait = -1;
    for (const std::unique_ptr<Active>& a : active_) {
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(a->deadline - std::chrono::steady_clock::now());
        const int ms = std::max(0, static_cast<int>(left.count()));
        wait = wait < 0 ? ms : std::min(wait, ms);
    }
    // A picture is being shrunk on the other thread: look again soon.
    if (pending_ > 0) wait = wait < 0 ? 4 : std::min(wait, 4);
    return wait;
}

void WindowCapture::tick() {
    const auto now = std::chrono::steady_clock::now();
    startNext();  // room may have come free on the other thread
    for (std::size_t i = 0; i < active_.size();) {
        if (now >= active_[i]->deadline) {
            finish(active_[i].get(), false);  // takes it out of the list
        } else {
            ++i;
        }
    }
}

void WindowCapture::startNext() {
    // Not while the other thread is behind: pictures waiting to be shrunk hold memory.
    while (active_.size() < maxParallel && !queue_.empty() && pending_ < 4) {
        Job job = std::move(queue_.front());
        queue_.pop_front();
        // The window's address is its handle's low 32 bits; nothing else is accepted.
        if (job.address.size() < 3 || !job.address.starts_with("0x") ||
            job.address.find_first_not_of("0123456789abcdef", 2) != std::string::npos)
            continue;
        const std::uint32_t handle = static_cast<std::uint32_t>(std::strtoull(job.address.c_str() + 2, nullptr, 16));
        static const hyprland_toplevel_export_frame_v1_listener listener = {
            .buffer = onBuffer,
            .damage = onDamage,
            .flags = onFlags,
            .ready = onReady,
            .failed = onFailed,
            .linux_dmabuf = onDmabuf,
            .buffer_done = onBufferDone,
        };
        auto started = std::make_unique<Active>();
        started->owner = this;
        started->address = job.address;
        started->maxEdge = job.maxEdge;
        started->deadline = std::chrono::steady_clock::now() + windowDeadline;
        started->frame = hyprland_toplevel_export_manager_v1_capture_toplevel(manager_, 0, handle);
        hyprland_toplevel_export_frame_v1_add_listener(started->frame, &listener, started.get());
        active_.push_back(std::move(started));
    }
}

void WindowCapture::finish(Active* current, bool ok) {
    const auto at = std::ranges::find_if(active_, [&](const std::unique_ptr<Active>& a) { return a.get() == current; });
    if (at == active_.end()) return;
    Active& done = **at;
    Result result;
    result.address = done.address;
    bool queued = false;
    if (ok && done.gpu) {
        // The picture is the buffer itself: nothing to convert.
        dmaWorked_ = true;
        dmaFailures_ = 0;
        auto image = std::make_shared<Image>();
        image->id = done.gpu->id();
        image->version = ++versions_;
        image->size = done.gpu->width();
        image->height = done.gpu->height();
        image->dma = done.gpu;
        image->flipped = done.flipped;
        result.image = std::move(image);
        result.width = done.gpu->width();
        result.height = done.gpu->height();
        static bool logged = false;
        if (!logged) {
            logged = true;
            std::fprintf(stderr, "window pictures: GPU buffers from %s (format %#x, layout %#llx)\n",
                         dma_ ? dma_->device().c_str() : "?", done.gpu->format(),
                         static_cast<unsigned long long>(done.gpu->modifier()));
        }
    } else if (!ok && done.gpu && !dmaWorked_ && dma_ && ++dmaFailures_ >= 6) {
        // Never a single picture that way: give it up and use shared memory from now on.
        std::fprintf(stderr, "window pictures: GPU buffers do not work here, using shared memory\n");
        dma_->disable();
    }
    if (ok && done.buffer) {
        if (!shmLogged_) {
            shmLogged_ = true;
            std::fprintf(stderr, "window pictures: shared memory\n");
        }
        std::uint64_t& id = imageIds()[done.address];
        if (id == 0) id = newImageId();
        Work job;
        job.address = done.address;
        job.width = done.width;
        job.height = done.height;
        job.stride = done.stride;
        job.format = done.format;
        job.flipped = done.flipped;
        job.maxEdge = done.maxEdge;
        job.id = id;
        job.version = ++versions_;
        job.generation = generation_;
        job.buffer = std::move(done.buffer);
        {
            const std::lock_guard guard(lock_);
            while (work_.size() >= 16) {  // only if something is badly wrong
                work_.pop_front();
                --pending_;
            }
            work_.push_back(std::move(job));
            ++pending_;
        }
        wake_.notify_one();
        queued = true;
    }
    if (done.frame) dropFrame(done);
    active_.erase(at);  // `done` is gone from here on
    if (!queued) results_.push_back(std::move(result));  // a failure is answered at once
    startNext();
}

void WindowCapture::onBuffer(void* data, hyprland_toplevel_export_frame_v1*, std::uint32_t format,
                             std::uint32_t width, std::uint32_t height, std::uint32_t stride) {
    Active& job = *static_cast<Active*>(data);
    job.answered = true;
    job.format = format;
    job.width = static_cast<int>(width);
    job.height = static_cast<int>(height);
    job.stride = static_cast<int>(stride);
    job.haveBuffer = true;
}

void WindowCapture::onFlags(void* data, hyprland_toplevel_export_frame_v1*, std::uint32_t flags) {
    static_cast<Active*>(data)->answered = true;
    static_cast<Active*>(data)->flipped = flags & HYPRLAND_TOPLEVEL_EXPORT_FRAME_V1_FLAGS_Y_INVERT;
}

void WindowCapture::onDmabuf(void* data, hyprland_toplevel_export_frame_v1*, std::uint32_t format,
                             std::uint32_t width, std::uint32_t height) {
    Active& job = *static_cast<Active*>(data);
    job.answered = true;
    job.haveDma = true;
    job.dmaFormat = format;
    job.dmaWidth = static_cast<int>(width);
    job.dmaHeight = static_cast<int>(height);
}

void WindowCapture::onBufferDone(void* data, hyprland_toplevel_export_frame_v1* frame) {
    Active& job = *static_cast<Active*>(data);
    job.answered = true;
    WindowCapture& self = *job.owner;
    if (job.haveDma && self.dma_ && self.dma_->has(job.dmaFormat)) {
        // A buffer nobody holds but the pool, of the right size, or a new one.
        const auto spare = std::ranges::find_if(self.gpuPool_, [&](const std::shared_ptr<DmaBuffer>& buffer) {
            return buffer.use_count() == 1 && buffer->matches(job.dmaWidth, job.dmaHeight, job.dmaFormat);
        });
        if (spare != self.gpuPool_.end()) {
            job.gpu = *spare;
        } else {
            self.trim();
            if (self.gpuPool_.size() >= 96) self.gpuPool_.erase(self.gpuPool_.begin());  // only if something is wrong
            job.gpu = self.dma_->allocate(job.dmaWidth, job.dmaHeight, job.dmaFormat);
            if (job.gpu) self.gpuPool_.push_back(job.gpu);
        }
        if (job.gpu) {
            // Without waiting for the window to change: an idle window must still answer.
            hyprland_toplevel_export_frame_v1_copy(frame, job.gpu->buffer(), 1);
            return;
        }
        // Could not make one: the shared-memory way below.
    }
    if (!job.haveBuffer || !capture::supported(job.format) || !self.formats_.has(job.format)) {
        self.finish(&job, false);
        return;
    }
    try {
        const auto spare = std::ranges::find_if(self.pool_, [&](const std::unique_ptr<ShmBuffer>& buffer) {
            return buffer->matches(job.width, job.height, job.stride, job.format);
        });
        if (spare != self.pool_.end()) {
            job.buffer = std::move(*spare);
            self.pool_.erase(spare);
        } else {
            job.buffer = std::make_unique<ShmBuffer>(self.shm_, job.width, job.height, job.stride, job.format);
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "window capture: %s\n", error.what());
        self.finish(&job, false);
        return;
    }
    // Without waiting for the window to change: an idle window must still answer.
    hyprland_toplevel_export_frame_v1_copy(frame, job.buffer->buffer(), 1);
}

void WindowCapture::onReady(void* data, hyprland_toplevel_export_frame_v1*, std::uint32_t, std::uint32_t,
                            std::uint32_t) {
    Active& job = *static_cast<Active*>(data);
    job.answered = true;
    job.owner->finish(&job, true);
}

void WindowCapture::onFailed(void* data, hyprland_toplevel_export_frame_v1*) {
    Active& job = *static_cast<Active*>(data);
    job.answered = true;
    job.owner->finish(&job, false);
}

// ---- A whole monitor ----------------------------------------------------------------

OutputCapture::OutputCapture(wl_shm* shm, const ShmFormats& formats, zwlr_screencopy_manager_v1* manager,
                             wl_output* output)
    : shm_(shm), formats_(formats) {
    static const zwlr_screencopy_frame_v1_listener listener = {
        .buffer = onBuffer,
        .flags = onFlags,
        .ready = onReady,
        .failed = onFailed,
        .damage = onDamage,
        .linux_dmabuf = onDmabuf,
        .buffer_done = onBufferDone,
    };
    handle_ = zwlr_screencopy_manager_v1_capture_output(manager, 0, output);
    version_ = wl_proxy_get_version(reinterpret_cast<wl_proxy*>(handle_));
    zwlr_screencopy_frame_v1_add_listener(handle_, &listener, this);
}

OutputCapture::~OutputCapture() {
    if (handle_) zwlr_screencopy_frame_v1_destroy(handle_);
}

void OutputCapture::fail() {
    if (handle_) {
        zwlr_screencopy_frame_v1_destroy(handle_);
        handle_ = nullptr;
    }
    frame_ = {};
    finished_ = true;
}

void OutputCapture::onBuffer(void* data, zwlr_screencopy_frame_v1* frame, std::uint32_t format,
                             std::uint32_t width, std::uint32_t height, std::uint32_t stride) {
    auto& self = *static_cast<OutputCapture*>(data);
    if (self.handle_ != frame) return;
    self.format_ = format;
    self.width_ = static_cast<int>(width);
    self.height_ = static_cast<int>(height);
    self.stride_ = static_cast<int>(stride);
    // Older versions have no buffer_done: this is the only offer, and the time to answer it.
    if (self.version_ < 3) onBufferDone(data, frame);
}

void OutputCapture::onFlags(void* data, zwlr_screencopy_frame_v1* frame, std::uint32_t flags) {
    auto& self = *static_cast<OutputCapture*>(data);
    if (self.handle_ != frame) return;
    self.flipped_ = flags & ZWLR_SCREENCOPY_FRAME_V1_FLAGS_Y_INVERT;
}

void OutputCapture::onBufferDone(void* data, zwlr_screencopy_frame_v1* frame) {
    auto& self = *static_cast<OutputCapture*>(data);
    if (self.handle_ != frame || self.copied_) return;
    if (!capture::supported(self.format_) || !self.formats_.has(self.format_)) {
        self.fail();
        return;
    }
    try {
        self.buffer_ = std::make_unique<ShmBuffer>(self.shm_, self.width_, self.height_, self.stride_, self.format_);
    } catch (const std::exception& error) {
        std::fprintf(stderr, "screen capture: %s\n", error.what());
        self.fail();
        return;
    }
    self.copied_ = true;
    zwlr_screencopy_frame_v1_copy(frame, self.buffer_->buffer());
}

void OutputCapture::onReady(void* data, zwlr_screencopy_frame_v1* frame, std::uint32_t, std::uint32_t,
                            std::uint32_t) {
    auto& self = *static_cast<OutputCapture*>(data);
    if (self.handle_ != frame) return;
    self.frame_ = {self.buffer_->data(), self.width_, self.height_, self.stride_, self.format_, self.flipped_};
    zwlr_screencopy_frame_v1_destroy(self.handle_);
    self.handle_ = nullptr;
    self.finished_ = true;
}

void OutputCapture::onFailed(void* data, zwlr_screencopy_frame_v1* frame) {
    auto& self = *static_cast<OutputCapture*>(data);
    if (self.handle_ != frame) return;
    self.fail();
}
