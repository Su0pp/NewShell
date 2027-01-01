#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "shell_window.hpp"
#include "spring.hpp"

class App;

// The toasts: new notifications that slide in beside the bar, on the monitor
// that has the focus. A layer-shell surface covers that edge, but only the
// cards take input. It exists while any toast shows or is leaving.
class Toasts : public ShellWindow {
public:
    Toasts(App& app, wl_output* output, std::string outputName);
    ~Toasts() override;

    const std::string& outputName() const { return outputName_; }

    // Every toast leaves, as when the control centre opens.
    void hideAll();
    // Nothing left to show: its owner deletes it.
    bool finished() const;

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    void pointerLeft() override;

private:
    struct Card {
        NotificationView note;
        Spring present{theme::springSpatial};
        bool leaving = false;
    };

    void sync();
    void advance(float seconds) override;
    bool moving() const override;
    Scene layout(Renderer& renderer) override;
    void laidOut() override;
    void activate(const Control& clicked);

    std::string outputName_;

    bool hidden_ = false;

    std::vector<Card> cards_;
    std::uint64_t revision_ = ~std::uint64_t{0};
};
