#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "keys.hpp"
#include "shell_window.hpp"
#include "scene.hpp"
#include "spring.hpp"

class App;

// The wallpaper switcher: a layer-shell surface along the bottom of a monitor with a
// carousel of the pictures in the wallpaper folder. Type to search, arrow keys or the wheel to
// move, Enter or a click on the middle picture to set it, Escape to leave.
class Switcher : public ShellWindow {
public:
    Switcher(App& app, wl_output* output, std::string outputName, std::vector<std::string> monitors);

    const std::string& outputName() const { return outputName_; }

    // Slides away. Whoever owns the switcher deletes it once finished() is true.
    void close();
    // Escape: a search first, then the switcher.
    void dismiss();
    void typed(const KeyPress& press);
    // A thumbnail arrived.
    void thumbnailsChanged() { requestRedraw(); }
    bool isOpen() const { return open_; }
    bool finished() const { return !open_ && slide_.value() <= 0.002f && drawn_; }

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerScrolled(int steps) override;
    void pointerLeft() override;

private:
    void advance(float seconds) override;
    bool moving() const override { return !slide_.resting() || !position_.resting(); }
    Scene layout(Renderer& renderer) override;
    void laidOut() override;
    void closed() override;
    void resized(int width, int height) override;
    void clickedElsewhere() override;
    SwitcherState gather();
    void refilter();
    void select(int index);
    void apply();
    void shuffle();
    void activate(const Control& clicked);
    std::string targetMonitor() const;  // empty for all of them

    std::string outputName_;
    std::vector<std::string> monitors_;

    bool grabTried_ = false;

    bool open_ = true;

    Spring slide_{theme::springSpatial};
    Spring position_{theme::springSpatial};

    std::string query_;
    bool allSelected_ = false;  // Ctrl+A: the next key replaces the whole search text
    std::vector<std::size_t> shown_;  // indices into the folder's list that match the search
    int index_ = 0;                   // in shown_
    std::string target_;              // a monitor's name, or "all"
    std::map<std::string, std::string> active_;  // monitor -> the picture it shows
    std::uint32_t seed_ = 0;
};
