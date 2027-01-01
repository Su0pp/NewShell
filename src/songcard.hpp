#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>

#include "shell_window.hpp"
#include "spring.hpp"

class App;

// The card that announces a new song: it slides in beside the bar, on the
// monitor that has the focus, stays a few seconds (while the pointer is on it,
// as long as that lasts) and slides away. Only the card takes input.
class SongCard : public ShellWindow {
public:
    SongCard(App& app, wl_output* output, std::string outputName);

    const std::string& outputName() const { return outputName_; }

    // A new song: shown again from the start of its time.
    void restart();
    // It slides away now.
    void hide();
    bool finished() const;
    // Milliseconds until it has to leave, or -1.
    int timeout() const;
    // Called when the event loop wakes up: starts the leaving when the time is up.
    void tick();
    // Asks for a redraw at the next turn of the event loop. For callers that may
    // be in the middle of drawing something else, which must keep its EGL surface.
    void invalidate() { pending_ = true; }

    void pointerButton(bool pressed) override;
    void pointerSecondary() override { hide(); requestRedraw(); }
    void pointerLeft() override;

private:
    void resized(int width, int height) override;
    void advance(float seconds) override { present_.step(seconds); }
    bool moving() const override { return !present_.resting(); }
    Scene layout(Renderer& renderer) override;
    void laidOut() override;
    void activate(const Control& clicked);

    std::string outputName_;

    bool leaving_ = false;
    bool pending_ = false;
    std::chrono::steady_clock::time_point until_;

    Spring present_{theme::springSpatial};
    std::uint64_t coverId_ = ~std::uint64_t{0};
    std::shared_ptr<const Image> blurred_;
    std::optional<CoverTint> tint_;
};
