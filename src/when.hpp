#pragma once

#include <string>

#include "ical.hpp"

// An event as people write one: "dentist tomorrow 14:30 for 45 min @ Mannerheimintie 5", "rent every month 1.2.",
// "holiday 24.12. - 27.12.".
struct PlannedEvent {
    std::string title, place;
    bool allDay = true;
    ical::Civil start = 0, end = 0;  // here; an all-day event's end is the morning after its last day
    std::string rule;    // an RRULE, "" when it does not repeat
    std::string repeat;  // in words: "every week"
    bool dated = false;  // a day or a time was given
};

// `now` is the time here.
PlannedEvent planEvent(const std::string& text, ical::Civil now);
// "Fri 25 December 2026, 14:00 – 15:00"; the year only when it is another one.
std::string spokenTime(ical::Civil start, ical::Civil end, bool allDay, ical::Civil now);
