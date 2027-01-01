#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "shell_window.hpp"
#include "spring.hpp"

class App;

// What the display shows.
struct OsdEvent {
    enum class Kind { Volume, Card };
    Kind kind = Kind::Card;
    std::string glyph, title, subtitle;
    float level = 0;     // volume: 1 is 100%
    bool muted = false;  // volume
    bool on = true;      // card: something that is on or off
    std::optional<theme::Color> swatch{};  // card: the tile shows this colour
};

// The on-screen display: a pill near the bottom edge of the focused monitor for volume changes,
// devices coming and going and the lock keys. It takes no input at all. It exists while it shows
// or is leaving.
class Osd : public ShellWindow {
public:
    Osd(App& app, wl_output* output, std::string outputName);

    const std::string& outputName() const { return outputName_; }
    // Shows it, or changes what it shows; the time starts again.
    void show(const OsdEvent& event);
    // Milliseconds until it starts to leave (-1: nothing to wait for).
    int timeout() const;
    // Starts it leaving when its time is up.
    void update();
    bool finished() const;

private:
    void advance(float seconds) override;
    bool moving() const override { return !present_.resting() || !bar_.resting() || !level_.resting(); }
    Scene layout(Renderer& renderer) override;

    std::string outputName_;

    bool leaving_ = false;
    std::chrono::steady_clock::time_point hideAt_;

    OsdEvent event_;
    Spring present_{theme::springSpatial};
    Spring bar_{theme::springSpatial};
    Spring level_{theme::springEffects};
};
