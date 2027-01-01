#include "layer.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>

#include "host.hpp"

using namespace std::chrono_literals;

LayerWindow::LayerWindow(Host& host, wl_output* output, zwlr_layer_shell_v1_layer layer, const char* name) : Window(host) {
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure =
            [](void* data, zwlr_layer_surface_v1* surface, std::uint32_t serial, std::uint32_t width, std::uint32_t height) {
                zwlr_layer_surface_v1_ack_configure(surface, serial);
                static_cast<LayerWindow*>(data)->resized(static_cast<int>(width), static_cast<int>(height));
            },
        .closed = [](void* data, zwlr_layer_surface_v1*) { static_cast<LayerWindow*>(data)->closed(); },
    };
    layer_ = zwlr_layer_shell_v1_get_layer_surface(host_.layerShell(), surface_, output, layer, name);
    zwlr_layer_surface_v1_add_listener(layer_, &layerListener, this);
    takeKeyboard(false);
}

LayerWindow::~LayerWindow() {
    endGrab();
    release();
    if (layer_) zwlr_layer_surface_v1_destroy(layer_);
}

void LayerWindow::place(std::uint32_t edges, float width, float height) {
    zwlr_layer_surface_v1_set_anchor(layer_, edges);
    zwlr_layer_surface_v1_set_size(layer_, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(height));
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
}

void LayerWindow::map() { wl_surface_commit(surface_); }

void LayerWindow::takeKeyboard(bool take) {
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, take ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                                                                  : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
}

void LayerWindow::grabFocus() {
    static const bool off = std::getenv("NEWSHELL_NO_FOCUS_GRAB") != nullptr;
    if (grab_ || off || !host_.focusGrabManager()) return;
    grabStart_ = std::chrono::steady_clock::now();
    static const hyprland_focus_grab_v1_listener listener = {
        .cleared = [](void* data, hyprland_focus_grab_v1*) {
            auto& self = *static_cast<LayerWindow*>(data);
            self.endGrab();
            const bool fresh = std::chrono::steady_clock::now() - self.grabStart_ < 400ms;
            if (!fresh && !self.onPanel()) self.clickedElsewhere();
        },
    };
    grab_ = hyprland_focus_grab_manager_v1_create_grab(host_.focusGrabManager());
    hyprland_focus_grab_v1_add_listener(grab_, &listener, this);
    hyprland_focus_grab_v1_add_surface(grab_, surface_);
    hyprland_focus_grab_v1_commit(grab_);
}

void LayerWindow::endGrab() {
    if (grab_) hyprland_focus_grab_v1_destroy(grab_);
    grab_ = nullptr;
}

void LayerWindow::setInput(const std::vector<Rect>& areas) {
    const auto same = [](const Rect& a, const Rect& b) {
        return a.x == b.x && a.y == b.y && a.width == b.width && a.height == b.height;
    };
    if (inputSet_ && std::ranges::equal(areas, input_, same)) return;
    input_ = areas;
    inputSet_ = true;
    wl_region* region = wl_compositor_create_region(host_.compositor());
    for (const Rect& area : areas) {
        const int x = static_cast<int>(std::floor(area.x)), y = static_cast<int>(std::floor(area.y));
        wl_region_add(region, x, y, static_cast<int>(std::ceil(area.x + area.width)) - x,
                      static_cast<int>(std::ceil(area.y + area.height)) - y);
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

Rect LayerWindow::fitted(const Rect& box, const Image& image) {
    const float w = static_cast<float>(std::max(1, image.size));
    const float h = static_cast<float>(image.height > 0 ? image.height : std::max(1, image.size));
    const float scale = std::min(box.width / w, box.height / h);
    return {box.x + (box.width - w * scale) / 2, box.y + (box.height - h * scale) / 2, w * scale, h * scale};
}
