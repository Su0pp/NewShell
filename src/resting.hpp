#pragma once

#include <chrono>
#include <optional>
#include <string>
#include <utility>

class App;

// Where the mouse is on a surface that has just opened. Hyprland tells positions on a layer surface from where the
// surface is drawn at that moment, so while it slides in a resting mouse seems to run over it, and what it was told
// last stays wrong until the mouse moves. Hyprland can be asked for the mouse itself, though.
class RestingMouse {
public:
    // The surface lies in the middle of the monitor; without a size it covers the monitor.
    RestingMouse(const App& app, std::string monitor, int width = 0, int height = 0);

    // True while positions the compositor tells are not to be taken as they come.
    bool settling() const { return std::chrono::steady_clock::now() - opened_ < std::chrono::seconds(2); }
    // The position on the surface; nothing when the compositor cannot be asked.
    std::optional<std::pair<float, float>> ask();

private:
    const App& app_;
    std::string monitor_;
    int width_, height_;
    std::chrono::steady_clock::time_point opened_ = std::chrono::steady_clock::now();
    std::optional<std::pair<float, float>> origin_;
    bool looked_ = false;
};
