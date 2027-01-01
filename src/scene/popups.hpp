#pragma once

// The cards of the bar's battery and volume popups.

#include "widgets.hpp"

namespace drawing {

struct PopupCards : Widgets {
    using Widgets::Widgets;

    Box battery(const PowerState& power);
    Box volume();
    // Puts them in the panel, which is open by so much. After fit().
    void place(const Box& cards, const Rect& panel, float opened);

    // Where the buttons lie that the lists of devices hang from, once their cards show.
    Rect outputMenu{}, inputMenu{};

private:
    Rect shown{};    // the panel, as far as it has grown
    float open = 0;

    Box card(Box inside, std::optional<Control> control);
    Box charge(const PowerState& power);
    Box peripherals(const PowerState& power);
    Box profiles(const PowerState& power);
    Box device(AudioTarget::Kind kind);
    Box apps();
    Box app(const AudioStream& app, float there);
    Box volumeRow(const std::string& id, float loud, bool muted, const char* icon, theme::Color active, theme::Color rest, bool there);
    Box loudness(float loud, bool muted, bool there);
    Box mute(const std::string& id, bool muted, const char* glyph, bool enabled);
};

}  // namespace drawing
