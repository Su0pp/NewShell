#include "host.hpp"

#include <algorithm>
#include <array>
#include <cerrno>
#include <cstring>
#include <format>
#include <stdexcept>

Monitor::~Monitor() {
    if (!handle) return;
    if (wl_output_get_version(handle) >= WL_OUTPUT_RELEASE_SINCE_VERSION) wl_output_release(handle);
    else wl_output_destroy(handle);
}

Host::~Host() { closeDisplay(); }

Renderer& Host::renderer() {
    if (!renderer_) {
        renderer_ = std::make_unique<Renderer>();
        egl_->onSwap([this] { if (renderer_) renderer_->flush(); });
    }
    return *renderer_;
}

void Host::openDisplay() {
    display_ = wl_display_connect(nullptr);
    if (!display_) throw std::runtime_error("cannot connect to a Wayland compositor");
}

void Host::bindGlobals() {
    static const wl_registry_listener registryListener = {
        .global = onGlobal,
        .global_remove = onGlobalRemove,
    };
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &registryListener, this);

    // First roundtrip lists the globals, second delivers monitor names.
    if (wl_display_roundtrip(display_) < 0 || wl_display_roundtrip(display_) < 0)
        throw std::runtime_error("lost the Wayland connection during startup");

    if (input_) input_->attachClipboard(dataManager_);
    if (!compositor_) throw std::runtime_error("compositor is too old or missing wl_compositor");
    if (!layerShell_) throw std::runtime_error("compositor does not support wlr-layer-shell");
}

void Host::closeDisplay() {
    input_.reset();
    renderer_.reset();
    egl_.reset();
    if (!display_) return;
    if (fractionalManager_) wp_fractional_scale_manager_v1_destroy(fractionalManager_);
    if (viewporter_) wp_viewporter_destroy(viewporter_);
    if (cursorShapes_) wp_cursor_shape_manager_v1_destroy(cursorShapes_);
    if (focusGrabs_) hyprland_focus_grab_manager_v1_destroy(focusGrabs_);
    if (outputPower_) zwlr_output_power_manager_v1_destroy(outputPower_);
    if (dataManager_) wl_data_device_manager_destroy(dataManager_);
    if (layerShell_) zwlr_layer_shell_v1_destroy(layerShell_);
    if (compositor_) wl_compositor_destroy(compositor_);
    if (registry_) wl_registry_destroy(registry_);
    wl_display_disconnect(display_);
    display_ = nullptr;
}

void Host::round() {
    const auto lost = [] { throw std::runtime_error(std::format("Wayland connection closed: {}", std::strerror(errno))); };

    // sd-bus may hold messages it has already read or still has to send, so the services get a turn before
    // sleeping. This comes before preparing to read Wayland, because drawing must not happen in between.
    loop_.runBefore();
    settle();

    // libwayland's protocol for polling its socket together with other things.
    while (wl_display_prepare_read(display_) != 0) {
        if (wl_display_dispatch_pending(display_) < 0) lost();
    }
    short waylandEvents = POLLIN;
    if (wl_display_flush(display_) < 0) {
        if (errno == EAGAIN) {
            waylandEvents |= POLLOUT;  // send the rest once there is room
        } else if (errno != EPIPE) {   // on EPIPE, read the compositor's reason first
            wl_display_cancel_read(display_);
            lost();
        }
    }
    std::array<pollfd, 2> own{{{wl_display_get_fd(display_), waylandEvents, 0}, {endFd_, POLLIN, 0}}};
    if (!loop_.sleep(own)) {
        const int problem = errno;
        wl_display_cancel_read(display_);
        if (problem == EINTR) return;
        throw std::runtime_error(std::format("poll failed: {}", std::strerror(problem)));
    }
    if (own[1].revents & POLLIN) {
        wl_display_cancel_read(display_);
        ended();
        return;
    }
    if (own[0].revents & (POLLIN | POLLERR | POLLHUP)) {
        if (wl_display_read_events(display_) < 0) lost();
    } else {
        wl_display_cancel_read(display_);
    }
    if (wl_display_dispatch_pending(display_) < 0) lost();

    loop_.runArrived();
    settle();
    loop_.runAfter();
    settle();
}

void Host::onGlobal(void* data, wl_registry* registry, std::uint32_t name, const char* interface, std::uint32_t version) {
    auto& host = *static_cast<Host*>(data);
    const std::string_view offer = interface;
    const auto take = [&]<typename T>(T*& place, const wl_interface& type, std::uint32_t wanted) {
        if (offer != type.name) return false;
        place = static_cast<T*>(wl_registry_bind(registry, name, &type, std::min(version, wanted)));
        return true;
    };
    if (take(host.compositor_, wl_compositor_interface, 6) || take(host.layerShell_, zwlr_layer_shell_v1_interface, 4) ||
        take(host.viewporter_, wp_viewporter_interface, 1) || take(host.fractionalManager_, wp_fractional_scale_manager_v1_interface, 1) ||
        take(host.cursorShapes_, wp_cursor_shape_manager_v1_interface, 1) || take(host.focusGrabs_, hyprland_focus_grab_manager_v1_interface, 1) ||
        take(host.outputPower_, zwlr_output_power_manager_v1_interface, 1) || take(host.dataManager_, wl_data_device_manager_interface, 3))
        return;
    if (wl_seat* seat = nullptr; !host.input_ && take(seat, wl_seat_interface, 5)) {
        // Created now so it hears the seat's first events.
        host.input_ = std::make_unique<Input>(host, seat);
        return;
    }
    if (offer != wl_output_interface.name) {
        host.offered(offer, name, version);
        return;
    }
    static const wl_output_listener outputListener = {
        .geometry = [](void*, wl_output*, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, const char*, const char*,
                       std::int32_t) {},
        .mode = [](void*, wl_output*, std::uint32_t, std::int32_t, std::int32_t, std::int32_t) {},
        .done = [](void* d, wl_output*) { static_cast<Monitor*>(d)->host->monitorsChanged(); },
        .scale = [](void*, wl_output*, std::int32_t) {},
        .name = [](void* d, wl_output*, const char* n) { static_cast<Monitor*>(d)->name = n; },
        .description = [](void*, wl_output*, const char*) {},
    };
    Monitor& monitor = host.newMonitor();
    monitor.host = &host;
    monitor.globalName = name;
    take(monitor.handle, wl_output_interface, 4);
    wl_output_add_listener(monitor.handle, &outputListener, &monitor);
    host.monitorCame(monitor);
}

void Host::onGlobalRemove(void* data, wl_registry*, std::uint32_t name) {
    auto& host = *static_cast<Host*>(data);
    host.monitorsChanged();
    host.monitorGone(name);
}
