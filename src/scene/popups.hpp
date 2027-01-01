#pragma once

// What is in the bar's popups: an app's menu, the batteries, the volume, and the month with what goes in its place.

#include "../calendar.hpp"
#include "widgets.hpp"

namespace drawing {

struct PopupCards : Widgets {
    using Widgets::Widgets;

    Box menu();
    Box battery(const PowerState& power);
    Box volume();
    // Puts them in the panel, which is open by so much. After fit().
    void place(const Box& cards, const Rect& panel, float opened);

    // Where the buttons lie that the lists of devices hang from, once their cards show.
    Rect outputMenu{}, inputMenu{};

private:
    Rect shown{};    // the panel, as far as it has grown
    float open = 0;

    float grown(const Rect& r) const;
    void entries(const std::vector<TrayEntry>& all, const Rect& area, float offset, float settled);
    Box entry(const TrayEntry& entry, bool leading);
    Box mark(const TrayEntry& entry, const Control& control, float ink);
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

// The month in the clock's popup, and a day's events or the forecast in its place. They are all the same size.
struct CalendarPages : Widgets {
    // Where the page lies and what it must keep clear of: the panel on screen, and the top of the player's row, which is
    // there by so much.
    struct Place {
        Rect panel;
        float left, rowY, player;
    };

    CalendarPages(Builder& builder, const Place& where) : Widgets(builder), at(where) {}

    void month(float opacity);
    void agenda(float opacity);
    void forecast(float opacity);

private:
    Place at;
    float opacity = 1;

    float clear(const Rect& r) const;
    Box part(Box box, float strength = 1);
    void place(Box page, float shown);

    Box days();
    Box day(const calendar::Day& cell, const std::vector<int>* marks);
    Box pageHead(ControlKind back, const std::string& title, float slid, std::optional<Box> right);
    Box event(const AgendaView::Row& event);
    Box weather(const WeatherView::Day& day, std::size_t index, float shift);
    Box hour(const WeatherView::Hour& hour);
};

}  // namespace drawing
