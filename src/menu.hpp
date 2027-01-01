#pragma once

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "keys.hpp"
#include "shell_window.hpp"
#include "resting.hpp"
#include "spring.hpp"

struct MenuEntry {
    std::string label, glyph;
    std::function<void()> act;
    bool danger = false;
    bool divided = false;  // a line above it
    bool atOnce = false;   // done while the menu still has the keyboard: only then the clipboard can be read
};

// A menu at the pointer, for the dock and the desktop: over the whole monitor, so that a click anywhere else
// closes it. Arrows, Enter and Escape work too.
class ContextMenu : public ShellWindow {
public:
    // `y` counts from the monitor's bottom edge when `fromBottom` is set; the menu then opens upwards.
    ContextMenu(App& app, wl_output* output, std::string outputName, float x, float y, bool fromBottom,
                std::vector<MenuEntry> entries);

    const std::string& outputName() const { return outputName_; }
    bool isOpen() const { return open_; }
    void close();
    bool finished() const { return gone() || (!open_ && present_.value() < 0.01f); }
    void typed(const KeyPress& press);

    void pointerButton(bool pressed) override;
    bool pointerMoved(float x, float y) override;
    void pointerSecondary() override { close(); }

private:
    void advance(float seconds) override { present_.step(seconds); }
    bool moving() const override { return !present_.resting(); }
    Scene layout(Renderer& renderer) override;
    void choose(int entry);

    std::string outputName_;
    RestingMouse resting_;
    float x_, y_;
    bool fromBottom_, open_ = true;
    std::vector<MenuEntry> entries_;
    int selected_ = -1;  // by the keys
    bool moved_ = false;  // the pointer has moved over it, not only been there
    Spring present_{theme::springFastSpatial, 0.0f};
    Rect card_{};
};
