#pragma once

#include <cstdint>
#include <ctime>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

// iCalendar files (RFC 5545), as far as showing events needs them: what is on when, repeats, exceptions,
// time zones and reminders.
namespace ical {

// Seconds of a clock on the wall, counted as if it hung in Greenwich.
using Civil = std::int64_t;

struct Stamp {
    Civil at = 0;
    std::string zone;   // "UTC", a zone's name, or "" for whatever time it is here
    bool date = false;  // only a day
};

struct Rule {
    enum class Every { Never, Day, Week, Month, Year } every = Every::Never;
    int interval = 1;
    int count = 0;  // 0: no end by number
    std::optional<Stamp> until;
    std::vector<int> months, monthDays, positions;
    std::vector<std::pair<int, int>> weekDays;  // which one (0: all, -1: the last) and the day (0: Monday)
    int weekStart = 0;
};

struct Event {
    std::string uid, title, place;
    Stamp start;
    std::int64_t length = 0;  // seconds; whole days of an event without times
    Rule rule;
    std::vector<Stamp> also, except;
    std::vector<int> alarms;  // seconds before the start
    bool allDay() const { return start.date; }
};

// A zone a file describes itself, for names nobody else knows.
struct ZonePart {
    Civil start = 0;
    int offset = 0;  // seconds east of Greenwich from then on
    Rule rule;
};

struct Calendar {
    std::string name;
    std::vector<Event> events;
    std::map<std::string, std::vector<ZonePart>> zones;
};

struct Occurrence {
    const Event* event = nullptr;
    std::time_t start = 0, end = 0;
};

// Never fails: what cannot be read is left out. `valid` says whether it was a calendar at all.
Calendar parse(std::string_view text, bool* valid = nullptr);
// What is on between two moments, in no order.
std::vector<Occurrence> between(const Calendar& calendar, std::time_t from, std::time_t to);

// A day and a time of day here, as a moment.
std::time_t hereAt(Civil at);
Civil civil(int year, int month, int day, int seconds = 0);
// For writing files.
std::string escaped(std::string_view text);
// One property as a line, folded as long ones have to be.
std::string line(std::string text);

}  // namespace ical
