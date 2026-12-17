#include "dmabuf.hpp"

#include <fcntl.h>
#include <gbm.h>
#include <sys/mman.h>
#include <unistd.h>
#include <xf86drm.h>

#include <EGL/eglext.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string_view>

namespace {

constexpr std::uint64_t modInvalid = 0x00ffffffffffffffULL;
constexpr std::size_t deadKept = 1024;

std::mutex deadLock;
DeadBuffers dead;
std::uint64_t lastId = 0;

std::uint64_t nextBufferId() {
    const std::lock_guard guard(deadLock);
    return ++lastId + (std::uint64_t{1} << 62);  // far from the ids pictures from art.cpp get
}

void bury(std::uint64_t id) {
    const std::lock_guard guard(deadLock);
    dead.ids.push_back(id);
    ++dead.next;
    if (dead.ids.size() > deadKept) dead.ids.erase(dead.ids.begin(), dead.ids.begin() + (dead.ids.size() - deadKept));
}

}  // namespace

std::vector<std::uint64_t> deadBuffersSince(std::uint64_t& since) {
    const std::lock_guard guard(deadLock);
    const std::uint64_t first = dead.next - dead.ids.size();
    if (since < first) since = first;
    std::vector<std::uint64_t> out(dead.ids.begin() + static_cast<std::ptrdiff_t>(since - first), dead.ids.end());
    since = dead.next;
    return out;
}

DmaBuffer::~DmaBuffer() {
    if (buffer_) wl_buffer_destroy(buffer_);
    for (int fd : fds_)
        if (fd >= 0) close(fd);
    if (bo_) gbm_bo_destroy(bo_);
    if (id_) bury(id_);
}

// ---- Support ------------------------------------------------------------------------

DmaBufSupport::DmaBufSupport(zwp_linux_dmabuf_v1* manager, EGLDisplay display)
    : manager_(manager), display_(display) {
    const char* listed = eglQueryString(display_, EGL_EXTENSIONS);
    const std::string_view extensions = listed ? listed : "";
    if (extensions.find("EGL_EXT_image_dma_buf_import") == std::string_view::npos ||
        extensions.find("EGL_KHR_image_base") == std::string_view::npos) {
        std::fprintf(stderr, "window pictures: EGL cannot import GPU buffers, using shared memory\n");
        disabled_ = true;
        return;
    }
    eglModifiers_ = extensions.find("EGL_EXT_image_dma_buf_import_modifiers") != std::string_view::npos;

    static const zwp_linux_dmabuf_feedback_v1_listener listener = {
        .done = onDone,
        .format_table = onFormatTable,
        .main_device = onMainDevice,
        .tranche_done = onTrancheDone,
        .tranche_target_device = onTrancheTarget,
        .tranche_formats = onTrancheFormats,
        .tranche_flags = onTrancheFlags,
    };
    feedback_ = zwp_linux_dmabuf_v1_get_default_feedback(manager_);
    zwp_linux_dmabuf_feedback_v1_add_listener(feedback_, &listener, this);
}

DmaBufSupport::~DmaBufSupport() {
    if (feedback_) zwp_linux_dmabuf_feedback_v1_destroy(feedback_);
    if (gbm_) gbm_device_destroy(gbm_);
    if (deviceFd_ >= 0) close(deviceFd_);
    if (manager_) zwp_linux_dmabuf_v1_destroy(manager_);
}

void DmaBufSupport::onFormatTable(void* data, zwp_linux_dmabuf_feedback_v1*, int fd, std::uint32_t size) {
    auto& self = *static_cast<DmaBufSupport*>(data);
    self.table_.clear();
    self.offered_.clear();
    self.checked_.clear();
    void* memory = size ? mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0) : MAP_FAILED;
    if (memory != MAP_FAILED) {
        struct Raw {
            std::uint32_t format, padding;
            std::uint64_t modifier;
        };
        const auto* raw = static_cast<const Raw*>(memory);
        for (std::size_t i = 0; i < size / sizeof(Raw); ++i) self.table_.push_back({raw[i].format, raw[i].modifier});
        munmap(memory, size);
    }
    close(fd);
}

void DmaBufSupport::onMainDevice(void* data, zwp_linux_dmabuf_feedback_v1*, wl_array* device) {
    auto& self = *static_cast<DmaBufSupport*>(data);
    self.mainDevice_ = 0;
    if (device->size == sizeof(dev_t)) {
        dev_t value = 0;
        std::memcpy(&value, device->data, sizeof value);
        self.mainDevice_ = static_cast<std::uint64_t>(value);
    }
}

void DmaBufSupport::onTrancheTarget(void* data, zwp_linux_dmabuf_feedback_v1*, wl_array* device) {
    auto& self = *static_cast<DmaBufSupport*>(data);
    self.trancheDevice_ = 0;
    if (device->size == sizeof(dev_t)) {
        dev_t value = 0;
        std::memcpy(&value, device->data, sizeof value);
        self.trancheDevice_ = static_cast<std::uint64_t>(value);
    }
}

void DmaBufSupport::onTrancheFormats(void* data, zwp_linux_dmabuf_feedback_v1*, wl_array* indices) {
    auto& self = *static_cast<DmaBufSupport*>(data);
    // Only what the compositor wants on its own GPU: another GPU's layouts are no use here.
    if (self.trancheDevice_ != self.mainDevice_) return;
    const auto* at = static_cast<const std::uint16_t*>(indices->data);
    for (std::size_t i = 0; i < indices->size / sizeof(std::uint16_t); ++i) {
        if (at[i] >= self.table_.size()) continue;
        const Entry& entry = self.table_[at[i]];
        auto& list = self.offered_[entry.format];
        if (std::ranges::find(list, entry.modifier) == list.end()) list.push_back(entry.modifier);
    }
}

void DmaBufSupport::onTrancheDone(void*, zwp_linux_dmabuf_feedback_v1*) {}

void DmaBufSupport::onDone(void* data, zwp_linux_dmabuf_feedback_v1*) {
    auto& self = *static_cast<DmaBufSupport*>(data);
    if (!self.gbm_) self.openDevice();
    self.done_ = self.gbm_ != nullptr;
}

void DmaBufSupport::openDevice() {
    if (mainDevice_ == 0) {
        std::fprintf(stderr, "window pictures: the compositor named no GPU, using shared memory\n");
        disabled_ = true;
        return;
    }
    drmDevicePtr device = nullptr;
    if (drmGetDeviceFromDevId(static_cast<dev_t>(mainDevice_), 0, &device) != 0 || !device) {
        std::fprintf(stderr, "window pictures: cannot find the compositor's GPU, using shared memory\n");
        disabled_ = true;
        return;
    }
    std::string node;
    if (device->available_nodes & (1 << DRM_NODE_RENDER)) node = device->nodes[DRM_NODE_RENDER];
    drmFreeDevice(&device);
    if (node.empty()) {
        std::fprintf(stderr, "window pictures: the compositor's GPU has no render node, using shared memory\n");
        disabled_ = true;
        return;
    }
    deviceFd_ = open(node.c_str(), O_RDWR | O_CLOEXEC);
    if (deviceFd_ >= 0) gbm_ = gbm_create_device(deviceFd_);
    if (!gbm_) {
        std::fprintf(stderr, "window pictures: cannot use %s for GPU buffers, using shared memory\n", node.c_str());
        if (deviceFd_ >= 0) close(deviceFd_);
        deviceFd_ = -1;
        disabled_ = true;
        return;
    }
    deviceName_ = node;
}

std::vector<std::uint64_t> DmaBufSupport::layouts(std::uint32_t format) const {
    std::vector<std::uint64_t> wanted;
    const auto offered = offered_.find(format);
    if (offered == offered_.end()) return wanted;
    if (!eglModifiers_) return offered->second;  // no way to ask EGL: trust the compositor's list
    auto query = reinterpret_cast<PFNEGLQUERYDMABUFMODIFIERSEXTPROC>(eglGetProcAddress("eglQueryDmaBufModifiersEXT"));
    if (!query) return offered->second;
    EGLint count = 0;
    if (!query(display_, static_cast<EGLint>(format), 0, nullptr, nullptr, &count) || count <= 0) return wanted;
    std::vector<EGLuint64KHR> mods(count);
    std::vector<EGLBoolean> externalOnly(count);
    if (!query(display_, static_cast<EGLint>(format), count, mods.data(), externalOnly.data(), &count)) return wanted;
    for (EGLint i = 0; i < count; ++i) {
        if (externalOnly[i]) continue;  // would need the external texture type
        if (std::ranges::find(offered->second, mods[i]) != offered->second.end()) wanted.push_back(mods[i]);
    }
    return wanted;
}

bool DmaBufSupport::has(std::uint32_t format) const {
    if (!usable()) return false;
    auto found = checked_.find(format);
    if (found == checked_.end()) found = checked_.emplace(format, !layouts(format).empty()).first;
    return found->second;
}

std::shared_ptr<DmaBuffer> DmaBufSupport::allocate(int width, int height, std::uint32_t format) {
    if (!usable() || width <= 0 || height <= 0) return nullptr;
    const std::vector<std::uint64_t> mods = layouts(format);
    if (mods.empty()) return nullptr;

    std::shared_ptr<DmaBuffer> buffer(new DmaBuffer());
    buffer->bo_ = gbm_bo_create_with_modifiers2(gbm_, static_cast<std::uint32_t>(width),
                                                static_cast<std::uint32_t>(height), format, mods.data(),
                                                static_cast<unsigned>(mods.size()), GBM_BO_USE_RENDERING);
    if (!buffer->bo_) return nullptr;
    buffer->width_ = width;
    buffer->height_ = height;
    buffer->format_ = format;
    buffer->modifier_ = gbm_bo_get_modifier(buffer->bo_);
    buffer->planes_ = std::min(gbm_bo_get_plane_count(buffer->bo_), DmaBuffer::maxPlanes);
    for (int plane = 0; plane < buffer->planes_; ++plane) {
        buffer->fds_[plane] = gbm_bo_get_fd_for_plane(buffer->bo_, plane);
        buffer->offsets_[plane] = gbm_bo_get_offset(buffer->bo_, plane);
        buffer->strides_[plane] = gbm_bo_get_stride_for_plane(buffer->bo_, plane);
        if (buffer->fds_[plane] < 0) return nullptr;  // the destructor cleans up
    }
    if (buffer->modifier_ == modInvalid) return nullptr;  // a layout nobody can name cannot be shared safely

    zwp_linux_buffer_params_v1* params = zwp_linux_dmabuf_v1_create_params(manager_);
    for (int plane = 0; plane < buffer->planes_; ++plane)
        zwp_linux_buffer_params_v1_add(params, buffer->fds_[plane], static_cast<std::uint32_t>(plane),
                                       buffer->offsets_[plane], buffer->strides_[plane],
                                       static_cast<std::uint32_t>(buffer->modifier_ >> 32),
                                       static_cast<std::uint32_t>(buffer->modifier_ & 0xffffffffu));
    buffer->buffer_ = zwp_linux_buffer_params_v1_create_immed(params, width, height, format, 0);
    zwp_linux_buffer_params_v1_destroy(params);
    if (!buffer->buffer_) return nullptr;
    buffer->id_ = nextBufferId();
    return buffer;
}
