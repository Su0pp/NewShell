// A mouse for a compositor that has none. Reads lines: "move <x> <y>", "down", "up", "right" (a click with that
// button), "wheel <steps>"; each is answered with "ok" once the compositor has it. Usage: mouse <width> <height> of the screen.
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <linux/input-event-codes.h>
#include <wayland-client.h>

#include "wlr-virtual-pointer-unstable-v1-client-protocol.h"

int main(int argc, char** argv) {
    if (argc != 3) return 2;
    const auto width = static_cast<std::uint32_t>(std::atoi(argv[1])), height = static_cast<std::uint32_t>(std::atoi(argv[2]));
    wl_display* display = wl_display_connect(nullptr);
    if (!display) return 1;
    zwlr_virtual_pointer_manager_v1* manager = nullptr;
    static const wl_registry_listener listener = {
        .global = [](void* data, wl_registry* registry, std::uint32_t name, const char* interface, std::uint32_t) {
            if (std::strcmp(interface, zwlr_virtual_pointer_manager_v1_interface.name) == 0)
                *static_cast<zwlr_virtual_pointer_manager_v1**>(data) =
                    static_cast<zwlr_virtual_pointer_manager_v1*>(wl_registry_bind(registry, name, &zwlr_virtual_pointer_manager_v1_interface, 1));
        },
        .global_remove = [](void*, wl_registry*, std::uint32_t) {},
    };
    wl_registry_add_listener(wl_display_get_registry(display), &listener, &manager);
    wl_display_roundtrip(display);
    if (!manager) return 1;
    zwlr_virtual_pointer_v1* mouse = zwlr_virtual_pointer_manager_v1_create_virtual_pointer(manager, nullptr);
    std::uint32_t time = 0;
    char line[128];
    while (std::fgets(line, sizeof line, stdin)) {
        unsigned x = 0, y = 0;
        int steps = 0;
        ++time;
        if (std::sscanf(line, "move %u %u", &x, &y) == 2) {
            zwlr_virtual_pointer_v1_motion_absolute(mouse, time, x, y, width, height);
        } else if (std::strncmp(line, "down", 4) == 0 || std::strncmp(line, "up", 2) == 0) {
            zwlr_virtual_pointer_v1_button(mouse, time, BTN_LEFT, line[0] == 'd' ? WL_POINTER_BUTTON_STATE_PRESSED : WL_POINTER_BUTTON_STATE_RELEASED);
        } else if (std::strncmp(line, "right", 5) == 0) {
            zwlr_virtual_pointer_v1_button(mouse, time, BTN_RIGHT, WL_POINTER_BUTTON_STATE_PRESSED);
            zwlr_virtual_pointer_v1_frame(mouse);
            wl_display_roundtrip(display);
            zwlr_virtual_pointer_v1_button(mouse, ++time, BTN_RIGHT, WL_POINTER_BUTTON_STATE_RELEASED);
        } else if (std::sscanf(line, "wheel %d", &steps) == 1) {
            zwlr_virtual_pointer_v1_axis_source(mouse, WL_POINTER_AXIS_SOURCE_WHEEL);
            zwlr_virtual_pointer_v1_axis_discrete(mouse, time, WL_POINTER_AXIS_VERTICAL_SCROLL, wl_fixed_from_int(15 * steps), steps);
        } else {
            continue;
        }
        zwlr_virtual_pointer_v1_frame(mouse);
        if (wl_display_roundtrip(display) < 0) return 1;
        std::puts("ok");
        std::fflush(stdout);
    }
    wl_display_disconnect(display);
    return 0;
}
