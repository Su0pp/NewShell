#pragma once

#include <array>
#include <chrono>
#include <string>

// One month as the calendar shows it: six weeks starting on Monday, with ISO
// 8601 week numbers.
namespace calendar {

struct Day {
    int number = 0;        // day of the month
    bool inMonth = false;  // false for the neighbouring months' days
    bool today = false;
    std::chrono::sys_days date;
};

struct Week {
    int number = 0;
    bool current = false;  // holds today
    std::array<Day, 7> days;  // Monday first
};

struct Month {
    std::string title;  // "November 2026"
    std::array<Week, 6> weeks;
};

// The month `offset` months away from the one holding `today`.
Month month(std::chrono::year_month_day today, int offset);

// ISO 8601: weeks start on Monday, and week 1 holds the year's first Thursday.
int isoWeek(std::chrono::sys_days day);

}  // namespace calendar
