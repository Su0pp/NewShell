#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "art.hpp"
#include "colour.hpp"
#include "keys.hpp"
#include "shell_window.hpp"

class App;

// The colour picker on one monitor: a still picture of it with a magnifier that follows the pointer.
// There is one on every monitor, so the pointer can go to any of them.
class Picker : public ShellWindow {
public:
    // Starts out invisible, only hiding the mouse cursor, so that the cursor is not in the picture
    // that show() is given.
    Picker(App& app, wl_output* output, std::string outputName);
    void show(std::shared_ptr<const Image> frozen);

    const std::string& outputName() const { return outputName_; }
    bool pointed() const { return pointer_.has_value(); }
    // The arrow keys move by one pixel, Enter takes the colour.
    void typed(const KeyPress& press);

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    void pointerScrolled(int steps) override;
    void pointerLeft() override;
    bool overClickable() const override { return false; }
    bool hidesCursor() const override { return !frozen_; }

private:
    void closed() override;
    Scene layout(Renderer& renderer) override;
    void underlay(Renderer& renderer) override;
    std::optional<Control> under() const override { return std::nullopt; }
    void take();
    Colour at(int x, int y) const;
    int column() const;  // the picture's pixel under the pointer
    int row() const;

    std::string outputName_;
    std::shared_ptr<const Image> frozen_;
    int across_ = 11;  // how many pixels the magnifier shows, always odd
};
