#pragma once

#include <chrono>
#include <cstdint>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "art.hpp"
#include "dmabuf.hpp"
#include "protocols.hpp"

// Pictures of what is on screen, for the overview: one window at a time through Hyprland's
// toplevel export, and a whole monitor through wlr-screencopy. Both fill a shared-memory
// buffer, which is turned into the premultiplied pictures the renderer takes.

namespace capture {

// wl_shm formats the pixel conversion understands.
bool supported(std::uint32_t format);

// Pixels as a compositor hands them over, as a picture shrunk by a whole number of times so its
// longer side is at most maxEdge. Null if the format is not supported or the size is nonsense.
// `flipped` is for rows stored bottom to top. The picture gets this id and version: a newer
// version with the same id replaces the old one on the GPU in place.
std::shared_ptr<Image> toImage(const std::uint8_t* data, int width, int height, int stride,
                               std::uint32_t format, bool flipped, int maxEdge, std::uint64_t id,
                               std::uint64_t version);

// A part of a picture as it comes from the compositor, as rows of RGBA. False when the part is not all in it.
struct Raw {
    const std::uint8_t* data = nullptr;
    int width = 0, height = 0, stride = 0;
    std::uint32_t format = 0;
    bool flipped = false;
};
bool cut(const Raw& picture, int x, int y, int width, int height, std::vector<unsigned char>& out);

// Blurs an opaque picture: `passes` box blurs of `radius` pixels.
void blur(Image& image, int radius, int passes);

}  // namespace capture

// A block of shared memory the compositor can write a picture into.
class ShmBuffer {
public:
    // Throws if the memory cannot be made.
    ShmBuffer(wl_shm* shm, int width, int height, int stride, std::uint32_t format);
    ~ShmBuffer();
    ShmBuffer(const ShmBuffer&) = delete;
    ShmBuffer& operator=(const ShmBuffer&) = delete;

    wl_buffer* buffer() const { return buffer_; }
    const std::uint8_t* data() const { return data_; }
    bool matches(int width, int height, int stride, std::uint32_t format) const {
        return width == width_ && height == height_ && stride == stride_ && format == format_;
    }

private:
    wl_buffer* buffer_ = nullptr;
    std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    int width_, height_, stride_;
    std::uint32_t format_;
};

// The formats the compositor says wl_shm takes; creating a buffer in another one would be a
// protocol error, which ends the connection.
class ShmFormats {
public:
    void attach(wl_shm* shm);
    bool has(std::uint32_t format) const;

private:
    static void onFormat(void* data, wl_shm* shm, std::uint32_t format);
    std::vector<std::uint32_t> formats_;
};

// Takes pictures of windows, one at a time, in the order they were asked for.
class WindowCapture {
public:
    WindowCapture(wl_shm* shm, const ShmFormats& formats, hyprland_toplevel_export_manager_v1* manager);
    ~WindowCapture();
    WindowCapture(const WindowCapture&) = delete;
    WindowCapture& operator=(const WindowCapture&) = delete;

    struct Result {
        std::string address;
        std::shared_ptr<const Image> image;  // null if the window could not be captured
        int width = 0, height = 0;           // the window's size in pixels
    };

    // Lets pictures come as GPU buffers when the compositor can do that: much faster than copying
    // them through memory. Without it (or when it fails) they come through shared memory.
    void useDmaBuf(DmaBufSupport* support) { dma_ = support; }
    // Pictures have been arriving as GPU buffers: cheap enough to refresh every window every frame.
    bool gpu() const { return dmaWorked_; }
    // Frees the GPU buffers nobody shows any more.
    void trim();
    // Queues a picture of a window, its longer side at most maxEdge. A window that is already
    // queued or being captured is not queued twice.
    void request(const std::string& address, int maxEdge);
    // Forgets what is queued and ignores what is on its way.
    void cancel();
    bool idle() const { return active_.empty() && queue_.empty(); }
    // No room for another capture at the moment (a few run at once, so that the compositor can
    // answer them in the same frame).
    bool busy() const { return active_.size() >= 4; }
    // Pictures that arrived since the last call.
    std::vector<Result> take();
    // Gives up on a capture that never finishes. Milliseconds until it would, -1 when none runs.
    int timeout() const;
    void tick();

private:
    struct Job {
        std::string address;
        int maxEdge;
    };
    struct Active;

    static void dropFrame(Active& frame);
    void startNext();
    void finish(Active* current, bool ok);

    static void onBuffer(void* data, hyprland_toplevel_export_frame_v1* frame, std::uint32_t format,
                         std::uint32_t width, std::uint32_t height, std::uint32_t stride);
    static void onDamage(void*, hyprland_toplevel_export_frame_v1*, std::uint32_t, std::uint32_t,
                         std::uint32_t, std::uint32_t) {}
    static void onFlags(void* data, hyprland_toplevel_export_frame_v1* frame, std::uint32_t flags);
    static void onReady(void* data, hyprland_toplevel_export_frame_v1* frame, std::uint32_t, std::uint32_t,
                        std::uint32_t);
    static void onFailed(void* data, hyprland_toplevel_export_frame_v1* frame);
    static void onDmabuf(void* data, hyprland_toplevel_export_frame_v1* frame, std::uint32_t format,
                         std::uint32_t width, std::uint32_t height);
    static void onBufferDone(void* data, hyprland_toplevel_export_frame_v1* frame);

    // A finished capture on its way to being shrunk. The shrinking runs on a thread of its own, so
    // that a big window does not stall the shell while the next one is already being captured.
    struct Work {
        std::string address;
        std::unique_ptr<ShmBuffer> buffer;
        int width = 0, height = 0, stride = 0, maxEdge = 0;
        std::uint32_t format = 0;
        bool flipped = false;
        std::uint64_t id = 0, version = 0, generation = 0;
    };
    struct Done {
        Result result;
        std::unique_ptr<ShmBuffer> buffer;  // handed back: only the main thread may destroy it
        std::uint64_t generation = 0;
    };
    void work();

    wl_shm* shm_;
    const ShmFormats& formats_;
    hyprland_toplevel_export_manager_v1* manager_;
    std::deque<Job> queue_;
    std::vector<std::unique_ptr<Active>> active_;
    std::vector<Result> results_;
    std::vector<std::unique_ptr<ShmBuffer>> pool_;  // buffers waiting for the next window of their size
    DmaBufSupport* dma_ = nullptr;
    std::vector<std::shared_ptr<DmaBuffer>> gpuPool_;  // in use while a picture or a capture holds one
    int dmaFailures_ = 0;                              // in a row, with none ever having worked
    bool dmaWorked_ = false;
    bool shmLogged_ = false;
    std::uint64_t versions_ = 0;
    std::uint64_t generation_ = 0;  // bumped by cancel(); older pictures are dropped
    std::mutex lock_;
    std::condition_variable wake_;
    std::deque<Work> work_;
    std::vector<Done> done_;
    bool stop_ = false;
    std::atomic<int> pending_{0};  // pictures being shrunk or waiting for it
    std::thread worker_;
};

// One picture of a whole monitor, for the blurred backdrop (and, later, screenshots).
class OutputCapture {
public:
    // What arrived: null pixels when it failed.
    using Frame = capture::Raw;

    OutputCapture(wl_shm* shm, const ShmFormats& formats, zwlr_screencopy_manager_v1* manager,
                  wl_output* output);
    ~OutputCapture();
    OutputCapture(const OutputCapture&) = delete;
    OutputCapture& operator=(const OutputCapture&) = delete;

    bool finished() const { return finished_; }
    // Valid once finished(); data is null when the capture failed.
    const Frame& frame() const { return frame_; }

private:
    void fail();

    static void onBuffer(void* data, zwlr_screencopy_frame_v1* frame, std::uint32_t format,
                         std::uint32_t width, std::uint32_t height, std::uint32_t stride);
    static void onFlags(void* data, zwlr_screencopy_frame_v1* frame, std::uint32_t flags);
    static void onReady(void* data, zwlr_screencopy_frame_v1* frame, std::uint32_t, std::uint32_t, std::uint32_t);
    static void onFailed(void* data, zwlr_screencopy_frame_v1* frame);
    static void onDamage(void*, zwlr_screencopy_frame_v1*, std::uint32_t, std::uint32_t, std::uint32_t, std::uint32_t) {}
    static void onDmabuf(void*, zwlr_screencopy_frame_v1*, std::uint32_t, std::uint32_t, std::uint32_t) {}
    static void onBufferDone(void* data, zwlr_screencopy_frame_v1* frame);

    wl_shm* shm_;
    const ShmFormats& formats_;
    zwlr_screencopy_frame_v1* handle_ = nullptr;
    std::unique_ptr<ShmBuffer> buffer_;
    Frame frame_;
    bool finished_ = false;
    bool copied_ = false;
    bool flipped_ = false;
    std::uint32_t format_ = 0;
    int width_ = 0, height_ = 0, stride_ = 0;
    std::uint32_t version_ = 1;
};
