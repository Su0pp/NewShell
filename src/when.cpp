#include "when.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <optional>
#include <vector>

namespace {

using namespace std::chrono;
using ical::Civil;
constexpr Civil daySeconds = 86400;

struct Word {
    std::string text, low;  // as written, and in small letters without a comma or the like at its end
};

std::vector<Word> wordsOf(const std::string& text) {
    std::vector<Word> out;
    for (std::size_t at = 0; at < text.size();) {
        const std::size_t end = std::min(text.find(' ', at), text.size());
        if (end > at) {
            Word word{text.substr(at, end - at), {}};
            for (const char c : word.text) word.low += static_cast<char>(c >= 'A' && c <= 'Z' ? c + 32 : c);
            while (word.low.size() > 1 && (word.low.back() == ',' || word.low.back() == ';')) word.low.pop_back();
            out.push_back(std::move(word));
        }
        at = end + 1;
    }
    return out;
}

int nameIn(const std::string& word, std::initializer_list<const char*> names) {
    // "fri", "friday", "fri.": three letters or more of the name.
    std::string bare = word;
    if (bare.ends_with('.')) bare.pop_back();
    if (bare.size() < 3) return -1;
    int i = 0;
    for (const char* name : names) {
        if (std::string_view(name).starts_with(bare)) return i;
        ++i;
    }
    return -1;
}
int weekdayNamed(const std::string& word) {
    if (word == "tues") return 1;
    if (word == "thur" || word == "thurs") return 3;
    const int found = nameIn(word, {"monday", "tuesday", "wednesday", "thursday", "friday", "saturday", "sunday"});
    // "sun", "mon" and so on are words for the day; "satu" is not one.
    if (found >= 0 && word.size() > 3 && !word.ends_with("day") && word != "tues") return -1;
    return found;
}
int monthNamed(const std::string& word) {
    if (word == "sept") return 9;
    const int found = nameIn(word, {"january", "february", "march", "april", "may", "june", "july", "august", "september", "october", "november", "december"});
    static constexpr std::size_t whole[] = {7, 8, 5, 5, 3, 4, 4, 6, 9, 7, 8, 8};
    if (found < 0) return 0;
    const std::size_t length = word.size() - (word.ends_with('.') ? 1 : 0);
    return length == 3 || length == whole[found] ? found + 1 : 0;
}

bool allDigits(const std::string& text) { return !text.empty() && text.size() < 5 && text.find_first_not_of("0123456789") == std::string::npos; }
// "25", "25.", "25th".
int dayNumber(std::string text) {
    for (const char* end : {"st", "nd", "rd", "th", "."})
        if (text.ends_with(end) && text.size() > std::string_view(end).size()) {
            text.resize(text.size() - std::string_view(end).size());
            break;
        }
    if (!allDigits(text)) return 0;
    const int n = std::atoi(text.c_str());
    return n >= 1 && n <= 31 ? n : 0;
}

Civil today(Civil now) { return now / daySeconds; }
int weekdayOf(Civil day) { return static_cast<int>((day + 3) % 7); }

// A date without a year is the next one there is.
std::optional<Civil> dateOf(int d, int m, int y, Civil now) {
    const auto at = [&](int inYear) -> std::optional<Civil> {
        const year_month_day date = year{inYear} / month{static_cast<unsigned>(m)} / day{static_cast<unsigned>(d)};
        if (m < 1 || m > 12 || !date.ok()) return std::nullopt;
        return sys_days{date}.time_since_epoch().count();
    };
    if (y) return at(y < 100 ? 2000 + y : y);
    const year_month_day here{sys_days{days{today(now)}}};
    for (int i = 0; i < 9; ++i)  // 29 February can be far away
        if (const auto found = at(static_cast<int>(here.year()) + i); found && *found >= today(now)) return found;
    return std::nullopt;
}

struct Read {
    Civil value = 0;
    std::size_t used = 0;  // words
};

std::optional<Read> date(const std::vector<Word>& words, std::size_t at, Civil now) {
    const std::string& word = words[at].low;
    const auto next = [&](std::size_t by) { return at + by < words.size() ? words[at + by].low : std::string(); };
    if (word == "today" || word == "tonight") return Read{today(now), 1};
    if (word == "tomorrow" || word == "tmrw") return Read{today(now) + 1, 1};
    if (word == "day" && next(1) == "after" && next(2) == "tomorrow") return Read{today(now) + 2, 3};
    if (word == "next" || word == "this") {
        const int weekday = weekdayNamed(next(1));
        if (weekday >= 0) {
            const int ahead = (weekday - weekdayOf(today(now)) + 7) % 7;
            // "next Friday" on a Wednesday is the one of the week after.
            const Civil monday = today(now) - weekdayOf(today(now));
            return Read{word == "next" ? monday + 7 + weekday : today(now) + ahead, 2};
        }
        if (word == "next" && next(1) == "week") return Read{today(now) - weekdayOf(today(now)) + 7, 2};
        return std::nullopt;
    }
    if (const int weekday = weekdayNamed(word); weekday >= 0) {
        const int ahead = (weekday - weekdayOf(today(now)) + 7) % 7;
        return Read{today(now) + (ahead ? ahead : 7), 1};
    }
    if (word == "in" && allDigits(next(1))) {
        const int n = std::atoi(next(1).c_str());
        const std::string unit = next(2);
        if (unit == "day" || unit == "days") return Read{today(now) + n, 3};
        if (unit == "week" || unit == "weeks") return Read{today(now) + 7 * n, 3};
        return std::nullopt;
    }
    int a = 0, b = 0, c = 0, used = 0;
    // 2026-12-25
    if (std::sscanf(word.c_str(), "%4d-%2d-%2d%n", &a, &b, &c, &used) == 3 && static_cast<std::size_t>(used) == word.size() && a > 1900)
        if (const auto found = dateOf(c, b, a, now)) return Read{*found, 1};
    // 25.12.2026, 25.12., 25/12, 25/12/26; the day comes first
    for (const char mark : {'.', '/'}) {
        const std::string pattern = std::string("%2d") + mark + "%2d" + mark + "%4d%n";
        a = b = c = used = 0;
        if (std::sscanf(word.c_str(), pattern.c_str(), &a, &b, &c, &used) == 3 && static_cast<std::size_t>(used) == word.size() && (c > 1900 || c < 100))
            if (const auto found = dateOf(a, b, c, now)) return Read{*found, 1};
        const std::string brief = std::string("%2d") + mark + "%2d%n";
        a = b = used = 0;
        if (std::sscanf(word.c_str(), brief.c_str(), &a, &b, &used) == 2) {
            const std::size_t rest = word.size() - static_cast<std::size_t>(used);
            if (rest == 0 || (rest == 1 && word.back() == '.'))
                if (const auto found = dateOf(a, b, 0, now)) return Read{*found, 1};
        }
    }
    // 25 December 2026, December 25
    const auto yearAfter = [&](std::size_t by) {
        const std::string text = next(by);
        const int y = allDigits(text) && text.size() == 4 ? std::atoi(text.c_str()) : 0;
        return y >= 1900 && y <= 2200 ? y : 0;
    };
    if (const int d = dayNumber(word))
        if (const int m = monthNamed(next(1))) {
            const int y = yearAfter(2);
            if (const auto found = dateOf(d, m, y, now)) return Read{*found, y ? 3u : 2u};
        }
    if (const int m = monthNamed(word))
        if (const int d = dayNumber(next(1))) {
            const int y = yearAfter(2);
            if (const auto found = dateOf(d, m, y, now)) return Read{*found, y ? 3u : 2u};
        }
    return std::nullopt;
}

// "14:30", "9.30", "2pm", "2:30pm", in minutes; -1 for anything else. A bare number only when `bare` allows it.
int timeOfDay(std::string word, bool bare) {
    int half = 0;
    for (const char* end : {"am", "a.m.", "pm", "p.m."})
        if (word.ends_with(end)) {
            half = end[0] == 'a' ? 1 : 2;
            word.resize(word.size() - std::string_view(end).size());
            break;
        }
    int h = 0, m = 0, used = 0;
    char mark = 0;
    if (std::sscanf(word.c_str(), "%2d%c%2d%n", &h, &mark, &m, &used) == 3 && static_cast<std::size_t>(used) == word.size() && (mark == ':' || mark == '.') &&
        word.size() - word.find(mark) == 3) {
    } else if (allDigits(word) && word.size() <= 2 && (half || bare)) {
        h = std::atoi(word.c_str());
        m = 0;
    } else {
        return -1;
    }
    if (half) {
        if (h < 1 || h > 12) return -1;
        h = h % 12 + (half == 2 ? 12 : 0);
    }
    return h >= 0 && h <= 23 && m >= 0 && m <= 59 ? h * 60 + m : -1;
}

// "2h", "90min", "1.5 hours", "1h30m", "45 minutes": minutes and how many words.
std::optional<Read> length(const std::vector<Word>& words, std::size_t at) {
    if (at >= words.size()) return std::nullopt;
    std::string word = words[at].low;
    std::size_t used = 1;
    if (word.find_first_not_of("0123456789.,") == std::string::npos && at + 1 < words.size()) {
        word += words[at + 1].low;
        used = 2;
    }
    if (word == "anhour" || word == "hour") return Read{60, used};
    double total = 0;
    const char* rest = word.c_str();
    while (*rest) {
        std::string digits;
        while ((*rest >= '0' && *rest <= '9') || *rest == '.' || *rest == ',') digits += *rest == ',' ? '.' : *rest, ++rest;
        std::string unit;
        while (*rest >= 'a' && *rest <= 'z') unit += *rest++;
        if (digits.empty() || (*rest && unit.empty())) return std::nullopt;
        double number = 0;
        if (std::sscanf(digits.c_str(), "%lf", &number) != 1) return std::nullopt;
        if (unit == "h" || unit == "hr" || unit == "hrs" || unit == "hour" || unit == "hours") total += number * 60;
        else if (unit == "m" || unit == "min" || unit == "mins" || unit == "minute" || unit == "minutes") total += number;
        else return std::nullopt;
    }
    if (total < 1 || total > 14 * 24 * 60) return std::nullopt;
    return Read{std::lround(total), used};
}

constexpr const char* dayCodes[] = {"MO", "TU", "WE", "TH", "FR", "SA", "SU"};
constexpr const char* dayNames[] = {"Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday", "Sunday"};

}  // namespace

PlannedEvent planEvent(const std::string& text, Civil now) {
    PlannedEvent out;
    std::vector<Word> words = wordsOf(text);
    // Everything after an @ is the place.
    for (std::size_t i = 0; i < words.size(); ++i) {
        if (words[i].text[0] != '@') continue;
        std::string place = words[i].text.substr(1);
        for (std::size_t j = i + 1; j < words.size(); ++j) place += (place.empty() ? "" : " ") + words[j].text;
        out.place = place;
        words.resize(i);
        break;
    }
    std::optional<Civil> day, lastDay;
    int from = -1, to = -1, minutes = 0;
    bool tonight = false;
    std::string title;
    const auto joins = [](const std::string& word) { return word == "-" || word == "\u2013" || word == "to" || word == "until" || word == "till"; };
    for (std::size_t i = 0; i < words.size();) {
        const std::string& word = words[i].low;
        const bool more = i + 1 < words.size();
        // Repeats.
        if (out.rule.empty()) {
            const auto repeat = [&](const char* rule, const char* inWords, std::size_t used) {
                out.rule = rule;
                out.repeat = inWords;
                i += used;
            };
            if (word == "daily") { repeat("FREQ=DAILY", "every day", 1); continue; }
            if (word == "weekly") { repeat("FREQ=WEEKLY", "every week", 1); continue; }
            if (word == "monthly") { repeat("FREQ=MONTHLY", "every month", 1); continue; }
            if (word == "yearly" || word == "annually") { repeat("FREQ=YEARLY", "every year", 1); continue; }
            if (word == "every" && more) {
                const std::string& what = words[i + 1].low;
                if (what == "day") { repeat("FREQ=DAILY", "every day", 2); continue; }
                if (what == "week") { repeat("FREQ=WEEKLY", "every week", 2); continue; }
                if (what == "month") { repeat("FREQ=MONTHLY", "every month", 2); continue; }
                if (what == "year") { repeat("FREQ=YEARLY", "every year", 2); continue; }
                if (what == "weekday" || what == "weekdays") { repeat("FREQ=WEEKLY;BYDAY=MO,TU,WE,TH,FR", "every weekday", 2); continue; }
                const bool other = what == "other" || what == "second";
                const int n = other ? 2 : allDigits(what) ? std::atoi(what.c_str()) : 0;
                if (n > 0 && i + 2 < words.size()) {
                    const std::string& unit = words[i + 2].low;
                    const char* every = unit == "day" || unit == "days" ? "DAILY" : unit == "week" || unit == "weeks" ? "WEEKLY"
                                        : unit == "month" || unit == "months" ? "MONTHLY" : unit == "year" || unit == "years" ? "YEARLY" : nullptr;
                    if (every) {
                        std::string single = unit;
                        if (single.ends_with('s')) single.pop_back();
                        repeat(std::format("FREQ={};INTERVAL={}", every, n).c_str(), (other ? "every other " + single : std::format("every {} {}s", n, single)).c_str(), 3);
                        continue;
                    }
                }
                std::string dayWord = what;
                if (dayWord.ends_with("days")) dayWord.pop_back();
                if (const int weekday = weekdayNamed(dayWord); weekday >= 0) {
                    repeat(std::format("FREQ=WEEKLY;BYDAY={}", dayCodes[weekday]).c_str(), std::format("every {}", dayNames[weekday]).c_str(), 2);
                    // Today counts when it is that day.
                    if (!day) day = today(now) + (weekday - weekdayOf(today(now)) + 7) % 7;
                    continue;
                }
            }
        }
        // "for 45 min"
        if (word == "for" && !minutes)
            if (const auto read = length(words, i + 1)) {
                minutes = static_cast<int>(read->value);
                i += 1 + read->used;
                continue;
            }
        // "in 20 minutes", "in 2 hours"
        if (word == "in" && from < 0)
            if (const auto read = length(words, i + 1)) {
                const Civil at = (now + read->value * 60 + 59) / 60 * 60;
                day = at / daySeconds;
                from = static_cast<int>(at % daySeconds / 60);
                i += 1 + read->used;
                continue;
            }
        // A time, or two with a dash between them.
        const bool led = (word == "at" || word == "from" || word == "kl" || word == "klo") && more;
        const std::string& timed = led ? words[i + 1].low : word;
        if (from < 0) {
            std::string first = timed, second;
            for (const std::string dash : {"-", "\u2013"})
                if (const std::size_t at = timed.find(dash); at != std::string::npos && at > 0 && second.empty() && at + dash.size() < timed.size()) {
                    first = timed.substr(0, at);
                    second = timed.substr(at + dash.size());
                }
            // "12-13" are hours; "3-4" more likely chapters.
            const bool hours = allDigits(first) && allDigits(second) && std::atoi(first.c_str()) >= 7 && std::atoi(second.c_str()) > std::atoi(first.c_str());
            const int start = timeOfDay(first, led || hours || (!second.empty() && timeOfDay(second, false) >= 0));
            if (start >= 0 && (second.empty() || timeOfDay(second, true) >= 0)) {
                from = start;
                if (!second.empty()) to = timeOfDay(second, true);
                i += led ? 2 : 1;
                if (to < 0 && i + 1 < words.size() && joins(words[i].low))
                    if (const int end = timeOfDay(words[i + 1].low, led); end >= 0) {
                        to = end;
                        i += 2;
                    }
                continue;
            }
        }
        // A day, or the first and the last one.
        const std::size_t skip = word == "on" || word == "from" ? 1 : 0;
        if (!day && i + skip < words.size()) {
            if (const auto read = date(words, i + skip, now)) {
                day = read->value;
                tonight = words[i + skip].low == "tonight";
                i += skip + read->used;
                if (i + 1 < words.size() && joins(words[i].low))
                    if (const auto end = date(words, i + 1, now)) {
                        // A stay that has begun already did so this year, not the next.
                        const year_month_day begun = year_month_day{sys_days{days{*day}}} - years{1};
                        if (end->value <= *day && begun.ok())
                            if (const Civil earlier = sys_days{begun}.time_since_epoch().count(); earlier < end->value && end->value - earlier < 300) day = earlier;
                        if (end->value > *day) {
                            lastDay = end->value;
                            i += 1 + end->used;
                        }
                    }
                continue;
            }
        } else if (day && !lastDay && !out.rule.empty() && out.rule.find("BYDAY") != std::string::npos) {
            // "every Monday from 4.1.": where it begins.
            if (const auto read = date(words, i + skip, now)) {
                day = read->value;
                i += skip + read->used;
                continue;
            }
        }
        title += (title.empty() ? "" : " ") + words[i].text;
        ++i;
    }
    while (title.ends_with(',') || title.ends_with(' ') || title.ends_with('-')) title.pop_back();
    out.title = title;
    out.dated = day || from >= 0;
    // Weekdays begin on one.
    if (out.repeat == "every weekday" && !day)
        for (day = today(now); weekdayOf(*day) > 4;) ++*day;
    if (from < 0 && tonight) from = 19 * 60;
    if (from < 0) {
        const Civil start = day.value_or(today(now));
        out.start = start * daySeconds;
        out.end = (lastDay.value_or(start) + 1) * daySeconds;
        return out;
    }
    out.allDay = false;
    // A time that is over today is meant for tomorrow.
    if (!day) day = today(now) + (from * 60 <= now % daySeconds ? 1 : 0);
    out.start = *day * daySeconds + from * 60;
    if (to >= 0) out.end = lastDay.value_or(*day) * daySeconds + to * 60;
    else out.end = lastDay.value_or(*day) * daySeconds + from * 60 + (minutes ? minutes : 60) * 60;
    if (out.end <= out.start) out.end += daySeconds;  // over midnight
    return out;
}

std::string spokenTime(Civil start, Civil end, bool allDay, Civil now) {
    static constexpr const char* months[] = {"January", "February", "March", "April", "May", "June", "July", "August", "September", "October", "November", "December"};
    const year here = year_month_day{sys_days{days{today(now)}}}.year();
    const auto dayText = [&](Civil at) {
        const Civil day = at / daySeconds;
        const year_month_day date{sys_days{days{day}}};
        const std::string name = day == today(now) ? "Today" : day == today(now) + 1 ? "Tomorrow" : std::string(dayNames[weekdayOf(day)]).substr(0, 3);
        std::string text = std::format("{}{} {} {}", name, name.size() > 3 ? "," : "", static_cast<unsigned>(date.day()), months[static_cast<unsigned>(date.month()) - 1]);
        if (date.year() != here) text += std::format(" {}", static_cast<int>(date.year()));
        return text;
    };
    const auto clock = [](Civil at) { return std::format("{:02}:{:02}", at % daySeconds / 3600, at % 3600 / 60); };
    if (allDay) {
        const Civil last = end - daySeconds;
        return last > start ? dayText(start) + " \u2013 " + dayText(last) : dayText(start);
    }
    if (end - start < daySeconds) return dayText(start) + ", " + clock(start) + (end > start ? " \u2013 " + clock(end) : "");
    return dayText(start) + " " + clock(start) + " \u2013 " + dayText(end) + " " + clock(end);
}
