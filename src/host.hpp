#pragma once

#include <poll.h>

#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

#include "egl.hpp"
#include "input.hpp"
#include "keys.hpp"
#include "loop.hpp"
#include "protocols.hpp"
#include "renderer.hpp"

class Host;
class PointerTarget;

// A connected monitor.
struct Monitor {
    Host* host = nullptr;
    wl_output* handle = nullptr;
    std::uint32_t globalName = 0;  // registry id, used when it is unplugged
    std::string name = "output";   // e.g. "DP-1"

    Monitor() = default;
    Monitor(const Monitor&) = delete;
    Monitor& operator=(const Monitor&) = delete;
    virtual ~Monitor();
};

// What a window needs of the program it is in: the connection to the compositor, drawing, the seat and the event
// loop. The shell is one such program (App), the login screen another (Greeter).
class Host {
public:
    virtual ~Host();
    Host(const Host&) = delete;
    Host& operator=(const Host&) = delete;

    wl_display* display() const { return display_; }
    void flushDisplay() { if (display_) wl_display_flush(display_); }
    wl_compositor* compositor() const { return compositor_; }
    zwlr_layer_shell_v1* layerShell() const { return layerShell_; }
    wp_viewporter* viewporter() const { return viewporter_; }
    wp_fractional_scale_manager_v1* fractionalScaleManager() const { return fractionalManager_; }
    wp_cursor_shape_manager_v1* cursorShapeManager() const { return cursorShapes_; }
    zwlr_output_power_manager_v1* outputPower() const { return outputPower_; }
    // nullptr outside Hyprland.
    hyprland_focus_grab_manager_v1* focusGrabManager() const { return focusGrabs_; }
    Input* input() const { return input_.get(); }  // nullptr without a seat
    const Egl& egl() const { return *egl_; }
    // Created on first use, so call it only with an EGL surface current.
    Renderer& renderer();

    // ---- What the seat asks and tells ----
    // (None of them pure: a seat that goes with a program that could not start still asks.)

    // What owns this surface, or nullptr.
    virtual PointerTarget* targetFor(const wl_surface*) const { return nullptr; }
    // A key meant for a text field.
    virtual void typed(const KeyPress&) {}
    // Escape, or a click beside everything.
    virtual void dismissPopups() {}
    // The keyboard went to one of our surfaces, or away (nullptr).
    virtual void keyboardMoved(const wl_surface*) {}
    // Caps Lock or another modifier changed.
    virtual void modifiersChanged() {}

protected:
    Host() = default;

    // Connects to the compositor and learns what it offers. Throws when something nothing works without is missing.
    void openDisplay();
    void bindGlobals();
    // Lets go of it all; for the destructor of the program, once everything that was made with it is gone.
    void closeDisplay();

    // A monitor came: this makes room for it, and is told once its handle is there. Its name follows a moment later,
    // or is there already when the program starts.
    virtual Monitor& newMonitor() = 0;
    virtual void monitorCame(Monitor&) {}
    virtual void monitorGone(std::uint32_t globalName) = 0;
    virtual void monitorsChanged() {}
    // Something else the compositor offers.
    virtual void offered(std::string_view /*interface*/, std::uint32_t /*name*/, std::uint32_t /*version*/) {}

    // One round of the event loop: sleep until something happens, then handle it.
    void round();
    // Between the parts of a round, for what they have put off.
    virtual void settle() {}
    // `endFd_` has something to read.
    virtual void ended() {}

    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    std::unique_ptr<Input> input_;  // the first seat's pointer and keyboard
    std::unique_ptr<Egl> egl_;
    std::unique_ptr<Renderer> renderer_;
    zwlr_output_power_manager_v1* outputPower_ = nullptr;
    Loop loop_;
    int endFd_ = -1;

private:
    static void onGlobal(void* data, wl_registry* registry, std::uint32_t name, const char* interface, std::uint32_t version);
    static void onGlobalRemove(void* data, wl_registry* registry, std::uint32_t name);

    wl_compositor* compositor_ = nullptr;
    zwlr_layer_shell_v1* layerShell_ = nullptr;
    wp_viewporter* viewporter_ = nullptr;
    wp_fractional_scale_manager_v1* fractionalManager_ = nullptr;
    wp_cursor_shape_manager_v1* cursorShapes_ = nullptr;
    hyprland_focus_grab_manager_v1* focusGrabs_ = nullptr;
    wl_data_device_manager* dataManager_ = nullptr;  // for pasting
};
