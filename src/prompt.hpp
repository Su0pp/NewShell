#pragma once

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>

#include "keys.hpp"
#include "shell_window.hpp"
#include "spring.hpp"

class App;

// The password prompt: a card in the middle of a dimmed monitor, shown while polkit waits for
// someone to prove who they are.
class Prompt : public ShellWindow {
public:
    Prompt(App& app, wl_output* output, std::string outputName);
    ~Prompt() override;

    const std::string& outputName() const { return outputName_; }
    // The request changed: a wrong password shakes the card, another request starts over.
    void changed();
    void typed(const KeyPress& press);
    // Escape: the program asking is told no.
    void dismiss();
    void close();
    bool isOpen() const { return open_; }
    void reopen();
    bool finished() const { return gone_ || (!open_ && present_.value() <= 0.01f); }

    void pointerButton(bool pressed) override;

private:
    void advance(float seconds) override {
        present_.step(seconds);
        shake_.step(seconds);
    }
    bool moving() const override { return !present_.resting() || !shake_.resting(); }
    Scene layout(Renderer& renderer) override;
    // Clicks go to the windows again while it fades.
    void laidOut() override { setInput(open_ ? std::vector<Rect>{whole()} : std::vector<Rect>{}); }
    void submit();
    void wipe();

    std::string outputName_;
    bool open_ = true;

    Spring present_{theme::springSpatial};
    Spring shake_{theme::springSpatial};
    std::string answer_;
    bool revealed_ = false;
    std::string cookie_;  // whose prompt is shown
    int failures_ = 0;
    PromptState shown_;  // kept for the way out, when the request is gone already
};
