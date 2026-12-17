#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include <EGL/egl.h>

#include "protocols.hpp"

struct gbm_device;
struct gbm_bo;

// GPU buffers for window pictures. The compositor draws into them and the renderer samples them
// as they are, so a frame never goes through the CPU.

// One buffer the compositor can draw a window into. Destroy it on the main thread.
class DmaBuffer {
public:
    static constexpr int maxPlanes = 4;

    ~DmaBuffer();
    DmaBuffer(const DmaBuffer&) = delete;
    DmaBuffer& operator=(const DmaBuffer&) = delete;

    wl_buffer* buffer() const { return buffer_; }
    std::uint64_t id() const { return id_; }
    int width() const { return width_; }
    int height() const { return height_; }
    std::uint32_t format() const { return format_; }
    std::uint64_t modifier() const { return modifier_; }
    int planes() const { return planes_; }
    int fd(int plane) const { return fds_[plane]; }
    std::uint32_t offset(int plane) const { return offsets_[plane]; }
    std::uint32_t stride(int plane) const { return strides_[plane]; }
    bool matches(int width, int height, std::uint32_t format) const {
        return width == width_ && height == height_ && format == format_;
    }

private:
    friend class DmaBufSupport;
    DmaBuffer() = default;

    gbm_bo* bo_ = nullptr;
    wl_buffer* buffer_ = nullptr;
    std::uint64_t id_ = 0;
    int width_ = 0, height_ = 0, planes_ = 0;
    std::uint32_t format_ = 0;
    std::uint64_t modifier_ = 0;
    int fds_[maxPlanes] = {-1, -1, -1, -1};
    std::uint32_t offsets_[maxPlanes] = {};
    std::uint32_t strides_[maxPlanes] = {};
};

// Ids of buffers destroyed since the start, oldest first with their running number: a renderer
// frees the textures it made of them (a texture keeps the GPU memory alive).
struct DeadBuffers {
    std::uint64_t next = 0;               // the number the next one gets
    std::vector<std::uint64_t> ids;       // the most recent ones; ids[i] has number next - ids.size() + i
};
// The ids with a number from `since` on; `since` becomes the number to ask from next time.
std::vector<std::uint64_t> deadBuffersSince(std::uint64_t& since);

// Finds out which GPU the compositor draws on and which formats it can draw into, and allocates
// buffers that both it and EGL can use.
class DmaBufSupport {
public:
    // `manager` must be zwp_linux_dmabuf_v1 version 4 or newer. Never throws: if something is
    // missing, usable() stays false and the shared-memory path is used.
    DmaBufSupport(zwp_linux_dmabuf_v1* manager, EGLDisplay display);
    ~DmaBufSupport();
    DmaBufSupport(const DmaBufSupport&) = delete;
    DmaBufSupport& operator=(const DmaBufSupport&) = delete;

    // The compositor has said what it can do and a buffer can be allocated.
    bool usable() const { return gbm_ && done_ && !disabled_; }
    // This format has at least one layout both sides can use.
    bool has(std::uint32_t format) const;
    // Null if it cannot be made.
    std::shared_ptr<DmaBuffer> allocate(int width, int height, std::uint32_t format);
    // Turns the path off for good (it did not work).
    void disable() { disabled_ = true; }
    const std::string& device() const { return deviceName_; }

private:
    static void onDone(void* data, zwp_linux_dmabuf_feedback_v1*);
    static void onFormatTable(void* data, zwp_linux_dmabuf_feedback_v1*, int fd, std::uint32_t size);
    static void onMainDevice(void* data, zwp_linux_dmabuf_feedback_v1*, wl_array* device);
    static void onTrancheDone(void* data, zwp_linux_dmabuf_feedback_v1*);
    static void onTrancheTarget(void* data, zwp_linux_dmabuf_feedback_v1*, wl_array* device);
    static void onTrancheFormats(void* data, zwp_linux_dmabuf_feedback_v1*, wl_array* indices);
    static void onTrancheFlags(void*, zwp_linux_dmabuf_feedback_v1*, std::uint32_t) {}

    void openDevice();
    std::vector<std::uint64_t> layouts(std::uint32_t format) const;  // compositor's, that EGL can sample

    zwp_linux_dmabuf_v1* manager_;
    zwp_linux_dmabuf_feedback_v1* feedback_ = nullptr;
    EGLDisplay display_;
    gbm_device* gbm_ = nullptr;
    int deviceFd_ = -1;
    std::string deviceName_;
    bool done_ = false;
    bool disabled_ = false;
    bool eglModifiers_ = false;

    struct Entry {
        std::uint32_t format;
        std::uint64_t modifier;
    };
    std::vector<Entry> table_;
    mutable std::map<std::uint32_t, bool> checked_;  // has() answers, until the feedback changes
    std::uint64_t mainDevice_ = 0;
    std::uint64_t trancheDevice_ = 0;
    std::map<std::uint32_t, std::vector<std::uint64_t>> offered_;  // what the compositor draws into
};
