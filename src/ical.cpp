#include "ical.hpp"

#include <glib.h>

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <functional>
#include <memory>

namespace ical {
namespace {

using namespace std::chrono;

constexpr Civil daySeconds = 86400;
constexpr std::size_t mostEvents = 50000;

Civil dayOf(Civil at) { return at >= 0 ? at / daySeconds : -((-at + daySeconds - 1) / daySeconds); }
int weekdayOf(Civil day) { return static_cast<int>(((day + 3) % 7 + 7) % 7); }  // 0: Monday; 1 January 1970 was a Thursday
year_month_day dateOf(Civil day) { return year_month_day{sys_days{days{day}}}; }
Civil dayAt(year_month_day date) { return sys_days{date}.time_since_epoch().count(); }

std::string upper(std::string_view text) {
    std::string out(text);
    for (char& c : out)
        if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
    return out;
}

std::vector<std::string_view> split(std::string_view text, char mark) {
    std::vector<std::string_view> out;
    for (std::size_t from = 0; from <= text.size();) {
        const std::size_t end = std::min(text.find(mark, from), text.size());
        if (end > from) out.push_back(text.substr(from, end - from));
        from = end + 1;
    }
    return out;
}

int number(std::string_view text) { return static_cast<int>(std::clamp(std::strtol(std::string(text).c_str(), nullptr, 10), -100000L, 100000L)); }

// ---- Time zones --------------------------------------------------------------------------------

GTimeZone* namedZone(const std::string& name) {
    struct Free {
        void operator()(GTimeZone* zone) const { g_time_zone_unref(zone); }
    };
    // Asked for by more than one thread.
    thread_local std::map<std::string, std::unique_ptr<GTimeZone, Free>> known;
    const auto it = known.find(name);
    if (it != known.end()) return it->second.get();
    GTimeZone* zone = g_time_zone_new_identifier(name.c_str());
    if (!zone) {
        // "/mozilla.org/20050126_1/Europe/Helsinki" and the like: the end of it is the name.
        std::size_t slash = name.rfind('/');
        for (int i = 0; !zone && i < 2 && slash != std::string::npos && slash > 0; ++i) {
            slash = name.rfind('/', slash - 1);
            const std::string end = name.substr(slash == std::string::npos ? 0 : slash + 1);
            if (end != name) zone = g_time_zone_new_identifier(end.c_str());
        }
    }
    known[name].reset(zone);
    return zone;
}

std::vector<Civil> repeats(const Rule& rule, Civil start, Civil from, Civil to, const std::function<bool(Civil)>& past);

int offsetIn(const std::vector<ZonePart>& parts, Civil at) {
    Civil latest = 0;
    int offset = parts.front().offset;
    bool found = false;
    for (const ZonePart& part : parts) {
        const auto consider = [&](Civil onset) {
            if (onset > at || (found && onset < latest)) return;
            latest = onset;
            offset = part.offset;
            found = true;
        };
        consider(part.start);
        if (part.rule.every == Rule::Every::Never) continue;
        for (const Civil onset : repeats(part.rule, part.start, at - 400 * daySeconds, at, [&](Civil c) { return part.rule.until && c > part.rule.until->at + daySeconds; }))
            consider(onset);
    }
    return offset;
}

std::time_t moment(const Calendar& calendar, const std::string& zone, Civil at) {
    if (zone == "UTC") return at;
    if (!zone.empty()) {
        if (GTimeZone* known = namedZone(zone)) {
            gint64 time = at;
            const int interval = g_time_zone_adjust_time(known, G_TIME_TYPE_STANDARD, &time);
            return time - g_time_zone_get_offset(known, interval);
        }
        const auto described = calendar.zones.find(zone);
        if (described != calendar.zones.end() && !described->second.empty()) return at - offsetIn(described->second, at);
    }
    return hereAt(at);
}

// ---- Repeats -------------------------------------------------------------------------------------------

bool fits(const std::vector<int>& wanted, int value) { return wanted.empty() || std::ranges::find(wanted, value) != wanted.end(); }

// The days of a month a rule names.
void monthDays(const Rule& rule, int startDay, year_month month, std::vector<Civil>& out) {
    const Civil first = dayAt(month / 1);
    const int length = static_cast<int>(static_cast<unsigned>((month / last).day()));
    const auto weekdayFits = [&](Civil day) {
        return rule.weekDays.empty() || std::ranges::any_of(rule.weekDays, [&](const auto& w) { return w.second == weekdayOf(day); });
    };
    if (!rule.monthDays.empty()) {
        for (const int wanted : rule.monthDays) {
            const int day = wanted < 0 ? length + 1 + wanted : wanted;
            if (day >= 1 && day <= length && weekdayFits(first + day - 1)) out.push_back(first + day - 1);
        }
    } else if (!rule.weekDays.empty()) {
        for (const auto& [which, weekday] : rule.weekDays) {
            const int lead = (weekday - weekdayOf(first) + 7) % 7;  // to the first such day
            const int amount = (length - lead - 1) / 7 + 1;
            for (int i = 0; i < amount; ++i)
                if (which == 0 || which == i + 1 || which == i - amount) out.push_back(first + lead + 7 * i);
        }
    } else if (startDay <= length) {
        out.push_back(first + startDay - 1);
    }
}

// The starts between two times. `past` says that a rule's end has been passed.
std::vector<Civil> repeats(const Rule& rule, Civil start, Civil from, Civil to, const std::function<bool(Civil)>& past) {
    using Every = Rule::Every;
    std::vector<Civil> out;
    const Civil firstDay = dayOf(start), time = start - firstDay * daySeconds;
    const Civil lastDay = dayOf(to);
    const year_month_day date = dateOf(firstDay);
    const int startDay = static_cast<int>(static_cast<unsigned>(date.day()));
    const auto step = static_cast<Civil>(std::max(1, rule.interval));
    const Civil weekStart = firstDay - (weekdayOf(firstDay) - rule.weekStart + 7) % 7;
    const year_month firstMonth = date.year() / date.month();

    // Without a number to count up to, everything long before the time asked about is skipped.
    std::int64_t i = 0;
    if (rule.count == 0 && dayOf(from) > firstDay) {
        const Civil gone = dayOf(from) - firstDay;
        const Civil longest = rule.every == Every::Day ? 1 : rule.every == Every::Week ? 7 : rule.every == Every::Month ? 31 : 366;
        i = std::max<std::int64_t>(0, gone / (longest * step) - 1);
    }
    int made = 0;
    bool first = i == 0;
    for (std::vector<Civil> found;; ++i) {
        found.clear();
        Civil begins = 0;
        if (rule.every == Every::Day) {
            begins = firstDay + i * step;
            const year_month_day day = dateOf(begins);
            const int length = static_cast<int>(static_cast<unsigned>((day.year() / day.month() / last).day()));
            const int inMonth = static_cast<int>(static_cast<unsigned>(day.day()));
            const bool dayFits = rule.monthDays.empty() || std::ranges::any_of(rule.monthDays, [&](int d) { return d == inMonth || d == inMonth - length - 1; });
            if (dayFits && fits(rule.months, static_cast<int>(static_cast<unsigned>(day.month()))) &&
                (rule.weekDays.empty() || std::ranges::any_of(rule.weekDays, [&](const auto& w) { return w.second == weekdayOf(begins); })))
                found.push_back(begins);
        } else if (rule.every == Every::Week) {
            begins = weekStart + i * step * 7;
            for (int d = 0; d < 7; ++d) {
                const Civil day = begins + d;
                const bool wanted = rule.weekDays.empty() ? weekdayOf(day) == weekdayOf(firstDay)
                                                          : std::ranges::any_of(rule.weekDays, [&](const auto& w) { return w.second == weekdayOf(day); });
                if (wanted && fits(rule.months, static_cast<int>(static_cast<unsigned>(dateOf(day).month())))) found.push_back(day);
            }
        } else if (rule.every == Every::Month) {
            const year_month month = firstMonth + months{i * step};
            begins = dayAt(month / 1);
            if (fits(rule.months, static_cast<int>(static_cast<unsigned>(month.month())))) monthDays(rule, startDay, month, found);
        } else if (rule.every == Every::Year) {
            const year inYear = date.year() + years{i * step};
            begins = dayAt(inYear / 1 / 1);
            if (rule.months.empty() && rule.monthDays.empty() && !rule.weekDays.empty()) {
                // The nth such day of the whole year.
                const int length = inYear.is_leap() ? 366 : 365;
                for (const auto& [which, weekday] : rule.weekDays) {
                    const int lead = (weekday - weekdayOf(begins) + 7) % 7, amount = (length - lead - 1) / 7 + 1;
                    for (int n = 0; n < amount; ++n)
                        if (which == 0 || which == n + 1 || which == n - amount) found.push_back(begins + lead + 7 * n);
                }
            } else {
                for (unsigned m = 1; m <= 12; ++m) {
                    const bool wanted = !rule.months.empty() ? fits(rule.months, static_cast<int>(m))
                                        : !rule.monthDays.empty() || month{m} == date.month();
                    if (wanted) monthDays(rule, startDay, inYear / month{m}, found);
                }
            }
        } else {
            begins = lastDay + 1;
        }
        std::ranges::sort(found);
        found.erase(std::ranges::unique(found).begin(), found.end());
        if (!rule.positions.empty()) {
            std::vector<Civil> chosen;
            const int amount = static_cast<int>(found.size());
            for (int at = 0; at < amount; ++at)
                if (fits(rule.positions, at + 1) || fits(rule.positions, at - amount)) chosen.push_back(found[static_cast<std::size_t>(at)]);
            found = std::move(chosen);
        }
        std::erase_if(found, [&](Civil day) { return day < firstDay; });
        // The start itself counts, also when the rule does not name its day.
        if (first && (found.empty() || found.front() != firstDay)) found.insert(found.begin(), firstDay);
        first = false;
        for (const Civil day : found) {
            const Civil at = day * daySeconds + time;
            if (past(at) || (rule.count > 0 && made >= rule.count) || day > lastDay) return out;
            ++made;
            if (at >= from && at <= to) out.push_back(at);
        }
        if (begins > lastDay) return out;
    }
}

// ---- Reading ---------------------------------------------------------------------------------------------

struct Property {
    std::string name;
    std::map<std::string, std::string> parameters;
    std::string value;
};

Property property(std::string_view line) {
    Property out;
    std::size_t at = line.find_first_of(";:");
    if (at == std::string_view::npos) return out;
    out.name = upper(line.substr(0, at));
    while (at < line.size() && line[at] == ';') {
        const std::size_t equals = line.find('=', at);
        if (equals == std::string_view::npos) return {};
        const std::string key = upper(line.substr(at + 1, equals - at - 1));
        std::size_t end = equals + 1;
        bool quoted = false;
        while (end < line.size() && (quoted || (line[end] != ';' && line[end] != ':'))) {
            if (line[end] == '"') quoted = !quoted;
            ++end;
        }
        std::string value(line.substr(equals + 1, end - equals - 1));
        std::erase(value, '"');
        out.parameters[key] = value;
        at = end;
    }
    if (at < line.size()) out.value = line.substr(at + 1);
    return out;
}

std::string plain(const std::string& text) {
    std::string out;
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '\\' && i + 1 < text.size()) {
            const char next = text[++i];
            out += next == 'n' || next == 'N' ? ' ' : next;
        } else {
            out += static_cast<unsigned char>(text[i]) < 32 ? ' ' : text[i];
        }
    }
    gchar* valid = g_utf8_make_valid(out.c_str(), static_cast<gssize>(out.size()));
    out = valid;
    g_free(valid);
    if (out.size() > 400) {
        out.resize(static_cast<std::size_t>(g_utf8_find_prev_char(out.c_str(), out.c_str() + 400) - out.c_str()));
        out += "\u2026";
    }
    const std::size_t from = out.find_first_not_of(' ');
    return from == std::string::npos ? "" : out.substr(from, out.find_last_not_of(' ') - from + 1);
}

std::optional<Stamp> stamp(std::string_view text, const std::string& zone) {
    const auto digits = [&](std::size_t from, std::size_t length) -> int {
        int value = 0;
        for (std::size_t i = from; i < from + length; ++i) {
            if (i >= text.size() || text[i] < '0' || text[i] > '9') return -1;
            value = value * 10 + (text[i] - '0');
        }
        return value;
    };
    const int y = digits(0, 4), m = digits(4, 2), d = digits(6, 2);
    if (y < 1 || m < 1 || d < 1 || !(year{y} / month{static_cast<unsigned>(m)} / day{static_cast<unsigned>(d)}).ok()) return std::nullopt;
    Stamp out;
    if (text.size() < 15 || text[8] != 'T') {
        out.at = civil(y, m, d);
        out.date = true;
        return out;
    }
    const int hour = digits(9, 2), minute = digits(11, 2), second = digits(13, 2);
    if (hour < 0 || hour > 23 || minute < 0 || minute > 59 || second < 0) return std::nullopt;
    out.at = civil(y, m, d, hour * 3600 + minute * 60 + std::min(second, 59));
    out.zone = text.size() > 15 && text[15] == 'Z' ? "UTC" : zone;
    if (out.zone == "Etc/UTC" || out.zone == "GMT") out.zone = "UTC";
    return out;
}

std::optional<Stamp> stamp(const Property& from) {
    const auto zone = from.parameters.find("TZID");
    return stamp(from.value, zone == from.parameters.end() ? "" : zone->second);
}

// "-PT15M", "P1DT2H", "P2W".
std::optional<std::int64_t> duration(std::string_view text) {
    bool negative = false;
    if (!text.empty() && (text[0] == '-' || text[0] == '+')) {
        negative = text[0] == '-';
        text.remove_prefix(1);
    }
    if (text.empty() || text[0] != 'P') return std::nullopt;
    std::int64_t total = 0, value = 0;
    for (const char c : text.substr(1)) {
        if (c >= '0' && c <= '9') {
            value = std::min<std::int64_t>(value * 10 + (c - '0'), 100000000);
            continue;
        }
        total += value * (c == 'W' ? 604800 : c == 'D' ? 86400 : c == 'H' ? 3600 : c == 'M' ? 60 : c == 'S' ? 1 : 0);
        if (c != 'T') value = 0;
    }
    return negative ? -total : total;
}

Rule rule(std::string_view text) {
    Rule out;
    static constexpr const char* names[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
    const auto weekday = [](std::string_view name) {
        for (int i = 0; i < 7; ++i)
            if (name == names[i]) return i;
        return -1;
    };
    const std::string whole = upper(text);
    for (const std::string_view part : split(whole, ';')) {
        const std::size_t equals = part.find('=');
        if (equals == std::string_view::npos) continue;
        const std::string_view key = part.substr(0, equals), value = part.substr(equals + 1);
        const auto list = [&](std::vector<int>& into, int most) {
            for (const std::string_view item : split(value, ','))
                if (const int n = number(item); n != 0 && std::abs(n) <= most) into.push_back(n);
        };
        if (key == "FREQ") {
            out.every = value == "DAILY" ? Rule::Every::Day : value == "WEEKLY" ? Rule::Every::Week : value == "MONTHLY" ? Rule::Every::Month
                        : value == "YEARLY" ? Rule::Every::Year : Rule::Every::Never;
        } else if (key == "INTERVAL") {
            out.interval = std::max(1, number(value));
        } else if (key == "COUNT") {
            out.count = std::max(0, number(value));
        } else if (key == "UNTIL") {
            out.until = stamp(value, "");
        } else if (key == "BYMONTH") {
            list(out.months, 12);
        } else if (key == "BYMONTHDAY") {
            list(out.monthDays, 31);
        } else if (key == "BYSETPOS") {
            list(out.positions, 366);
        } else if (key == "WKST") {
            out.weekStart = std::max(0, weekday(value));
        } else if (key == "BYDAY") {
            for (const std::string_view item : split(value, ',')) {
                if (item.size() < 2) continue;
                const int day = weekday(item.substr(item.size() - 2));
                if (day >= 0) out.weekDays.emplace_back(item.size() > 2 ? number(item.substr(0, item.size() - 2)) : 0, day);
            }
        }
    }
    return out;
}

// "+0200", "-053000".
int offset(std::string_view text) {
    if (text.size() < 5) return 0;
    const int value = number(text.substr(1, 2)) * 3600 + number(text.substr(3, 2)) * 60;
    return text[0] == '-' ? -value : value;
}

}  // namespace

std::time_t hereAt(Civil at) {
    const Civil day = dayOf(at), left = at - day * daySeconds;
    const year_month_day date = dateOf(day);
    std::tm tm{};
    tm.tm_year = static_cast<int>(date.year()) - 1900;
    tm.tm_mon = static_cast<int>(static_cast<unsigned>(date.month())) - 1;
    tm.tm_mday = static_cast<int>(static_cast<unsigned>(date.day()));
    tm.tm_hour = static_cast<int>(left / 3600);
    tm.tm_min = static_cast<int>(left / 60 % 60);
    tm.tm_sec = static_cast<int>(left % 60);
    tm.tm_isdst = -1;
    return std::mktime(&tm);
}

Civil civil(int y, int m, int d, int seconds) {
    return dayAt(year{y} / month{static_cast<unsigned>(m)} / day{static_cast<unsigned>(d)}) * daySeconds + seconds;
}

Calendar parse(std::string_view text, bool* valid) {
    Calendar out;
    bool calendar = false;
    std::vector<std::string> open;  // the components around the line
    struct Reading {
        Event event;
        bool started = false, cancelled = false;
        std::optional<Stamp> end, replaces;
        std::optional<std::int64_t> length;
    } now;
    struct Alarm {
        std::optional<std::int64_t> before;
        std::optional<Stamp> at;
        bool fromEnd = false;
    } alarm;
    std::vector<Alarm> alarms;
    std::string zoneName;
    ZonePart part;
    struct Replaced {
        std::string uid;
        Stamp at;
    };
    std::vector<Replaced> replaced;

    const auto finish = [&] {
        Reading& r = now;
        if (r.replaces && !r.event.uid.empty()) replaced.push_back({r.event.uid, *r.replaces});
        if (!r.started || r.cancelled || out.events.size() >= mostEvents) return;
        Event& event = r.event;
        if (event.allDay()) {
            event.length = daySeconds;
            if (r.end) event.length = std::max<std::int64_t>(daySeconds, (dayOf(r.end->at) - dayOf(event.start.at)) * daySeconds);
            else if (r.length) event.length = std::max<std::int64_t>(daySeconds, *r.length / daySeconds * daySeconds);
        } else if (r.end) {
            event.length = std::max<std::int64_t>(0, moment(out, r.end->zone, r.end->at) - moment(out, event.start.zone, event.start.at));
        } else if (r.length) {
            event.length = std::max<std::int64_t>(0, *r.length);
        }
        for (const Alarm& a : alarms) {
            std::int64_t before = 0;
            if (a.before) before = -*a.before - (a.fromEnd ? event.length : 0);
            else if (a.at) before = moment(out, event.start.zone, event.start.at) - moment(out, a.at->zone, a.at->at);
            else continue;
            if (before >= -7 * daySeconds && before <= 60 * daySeconds) event.alarms.push_back(static_cast<int>(before));
        }
        std::ranges::sort(event.alarms);
        event.alarms.erase(std::ranges::unique(event.alarms).begin(), event.alarms.end());
        if (event.alarms.size() > 6) event.alarms.resize(6);
        if (r.replaces) event.rule = {};  // one of a series, moved
        out.events.push_back(std::move(event));
    };

    const auto read = [&](std::string_view raw) {
        const Property p = property(raw);
        if (p.name.empty()) return;
        if (p.name == "BEGIN") {
            const std::string what = upper(p.value);
            open.push_back(what);
            if (what == "VCALENDAR") calendar = true;
            else if (what == "VEVENT") now = {}, alarms.clear();
            else if (what == "VALARM") alarm = {};
            else if (what == "VTIMEZONE") zoneName.clear();
            else if (what == "STANDARD" || what == "DAYLIGHT") part = {};
            return;
        }
        if (p.name == "END") {
            const std::string what = upper(p.value);
            if (what == "VEVENT") finish();
            else if (what == "VALARM") alarms.push_back(alarm);
            else if (what == "STANDARD" || what == "DAYLIGHT") {
                if (!zoneName.empty()) out.zones[zoneName].push_back(part);
            }
            if (!open.empty()) open.pop_back();
            return;
        }
        const std::string inside = open.empty() ? "" : open.back();
        if (inside == "VCALENDAR") {
            if (p.name == "X-WR-CALNAME" || (p.name == "NAME" && out.name.empty())) out.name = plain(p.value);
        } else if (inside == "VTIMEZONE") {
            if (p.name == "TZID") zoneName = p.value;
        } else if (inside == "STANDARD" || inside == "DAYLIGHT") {
            if (p.name == "DTSTART") {
                if (const auto at = stamp(p)) part.start = at->at;
            } else if (p.name == "TZOFFSETTO") {
                part.offset = offset(p.value);
            } else if (p.name == "RRULE") {
                part.rule = rule(p.value);
            }
        } else if (inside == "VALARM") {
            if (p.name == "TRIGGER") {
                alarm.before = duration(p.value);
                if (!alarm.before) alarm.at = stamp(p);
                const auto related = p.parameters.find("RELATED");
                alarm.fromEnd = related != p.parameters.end() && upper(related->second) == "END";
            }
        } else if (inside == "VEVENT") {
            Event& event = now.event;
            if (p.name == "UID") event.uid = p.value;
            else if (p.name == "SUMMARY") event.title = plain(p.value);
            else if (p.name == "LOCATION") event.place = plain(p.value);
            else if (p.name == "STATUS") now.cancelled = upper(p.value) == "CANCELLED";
            else if (p.name == "DTSTART") {
                if (const auto at = stamp(p)) event.start = *at, now.started = true;
            } else if (p.name == "DTEND") now.end = stamp(p);
            else if (p.name == "DURATION") now.length = duration(p.value);
            else if (p.name == "RRULE") event.rule = rule(p.value);
            else if (p.name == "RECURRENCE-ID") now.replaces = stamp(p);
            else if (p.name == "EXDATE" || p.name == "RDATE") {
                const auto zone = p.parameters.find("TZID");
                for (const std::string_view item : split(p.value, ','))
                    if (const auto at = stamp(item, zone == p.parameters.end() ? "" : zone->second))
                        (p.name == "EXDATE" ? event.except : event.also).push_back(*at);
            }
        }
    };

    // Long lines go on in the next one, which then starts with a space.
    std::string line;
    if (text.starts_with("\xEF\xBB\xBF")) text.remove_prefix(3);
    while (!text.empty()) {
        const std::size_t end = std::min(text.find('\n'), text.size());
        std::string_view next = text.substr(0, end);
        text.remove_prefix(std::min(end + 1, text.size()));
        if (next.ends_with('\r')) next.remove_suffix(1);
        if (!next.empty() && (next[0] == ' ' || next[0] == '\t')) {
            if (line.size() < 20000) line += next.substr(1);
            continue;
        }
        if (!line.empty()) read(line);
        line = next;
    }
    if (!line.empty()) read(line);

    // What was moved or called off is taken out of its series.
    if (!replaced.empty()) {
        std::multimap<std::string, Stamp> gone;
        for (Replaced& r : replaced) gone.emplace(r.uid, r.at);
        for (Event& event : out.events) {
            if (event.rule.every == Rule::Every::Never && event.also.empty()) continue;
            const auto [from, to] = gone.equal_range(event.uid);
            for (auto it = from; it != to; ++it) event.except.push_back(it->second);
        }
    }
    if (valid) *valid = calendar;
    return out;
}

std::vector<Occurrence> between(const Calendar& calendar, std::time_t from, std::time_t to) {
    std::vector<Occurrence> out;
    for (const Event& event : calendar.events) {
        const auto add = [&](const std::string& zone, Civil at) {
            Occurrence one{&event, 0, 0};
            if (event.allDay()) {
                one.start = hereAt(at);
                one.end = hereAt(at + event.length);
            } else {
                one.start = moment(calendar, zone, at);
                one.end = one.start + event.length;
            }
            // Something without a length is on at its moment.
            if (one.start >= to || (one.end <= from && !(one.end == one.start && one.start == from))) return;
            for (const Stamp& gone : event.except) {
                if (gone.date ? dayOf(gone.at) == dayOf(at) : moment(calendar, gone.zone, gone.at) == (event.allDay() ? hereAt(at) : one.start)) return;
            }
            out.push_back(one);
        };
        // Zones are at most a day apart.
        const Civil early = static_cast<Civil>(from) - event.length - 2 * daySeconds, late = static_cast<Civil>(to) + 2 * daySeconds;
        if (event.rule.every == Rule::Every::Never) {
            if (event.start.at >= early && event.start.at <= late) add(event.start.zone, event.start.at);
        } else if (event.start.at <= late) {
            const std::optional<Stamp>& until = event.rule.until;
            const std::time_t end = until && !until->date ? moment(calendar, until->zone.empty() ? event.start.zone : until->zone, until->at) : 0;
            for (const Civil at : repeats(event.rule, event.start.at, early, late, [&](Civil c) {
                     if (!until) return false;
                     if (until->date || event.allDay()) return dayOf(c) > dayOf(until->at);
                     return moment(calendar, event.start.zone, c) > end;
                 }))
                add(event.start.zone, at);
        }
        for (const Stamp& at : event.also)
            if (at.at >= early && at.at <= late) add(at.zone, at.at);
    }
    return out;
}

std::string escaped(std::string_view text) {
    std::string out;
    for (const char c : text) {
        if (c == '\\' || c == ',' || c == ';') out += '\\';
        if (c == '\n') out += "\\n";
        else if (static_cast<unsigned char>(c) >= 32) out += c;
    }
    return out;
}

std::string line(std::string text) {
    std::string out;
    while (text.size() > 74) {
        std::size_t cut = 74;
        while (cut > 1 && (static_cast<unsigned char>(text[cut]) & 0xC0) == 0x80) --cut;
        out += text.substr(0, cut) + "\r\n ";
        text.erase(0, cut);
    }
    return out + text + "\r\n";
}

}  // namespace ical
