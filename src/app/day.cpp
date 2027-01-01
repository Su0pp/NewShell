// The calendar's events and the weather, as the surfaces show them.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <format>
#include <utility>

#include "../settings.hpp"

void App::watchDay() {
    loop_.before([this] {
        const Settings& settings = Settings::get();
        weather_->update(settings.nightLatitude(), settings.nightLongitude(), settings.weather());
        agenda_->update();
    });
    loop_.service<Weather>(weather_, [this](Weather& weather) {
        if (!weather.collect()) return;
        redrawSoon();
        if (launcher_ && launcher_->isOpen()) launcher_->placesChanged();
    });
    loop_.service<Agenda>(agenda_, [this](Agenda& agenda) {
        if (!agenda.collect()) return;
        redrawSoon();
        if (launcher_ && launcher_->isOpen()) launcher_->calendarsChanged();
    });
    loop_.after([this] { checkAgenda(); });
}

namespace {
// The time here as the calendar counts it.
ical::Civil civilOf(std::time_t at) {
    std::tm local{};
    localtime_r(&at, &local);
    return ical::civil(local.tm_year + 1900, local.tm_mon + 1, local.tm_mday, local.tm_hour * 3600 + local.tm_min * 60 + local.tm_sec);
}
std::string clockText(std::time_t at) {
    std::tm local{};
    localtime_r(&at, &local);
    return std::format("{:02}:{:02}", local.tm_hour, local.tm_min);
}
}  // namespace

AgendaView App::agendaView(std::int64_t day) const {
    AgendaView view;
    const std::chrono::sys_days date{std::chrono::days{day}};
    const std::int64_t today = std::chrono::sys_days{Clock::today()}.time_since_epoch().count();
    if (day == today) view.title = "Today";
    else if (day == today + 1) view.title = "Tomorrow";
    else if (day == today - 1) view.title = "Yesterday";
    else {
        const std::time_t noon = ical::hereAt(day * 86400 + 43200);
        std::tm local{};
        localtime_r(&noon, &local);
        char text[48];
        std::strftime(text, sizeof text, "%a %-d %B", &local);
        view.title = text;
    }
    if (!agenda_) return view;
    const std::time_t from = ical::hereAt(day * 86400), to = ical::hereAt((day + 1) * 86400);
    for (const Agenda::Entry& entry : agenda_->onDay(date)) {
        AgendaView::Row row;
        row.title = entry.title;
        row.uid = entry.uid;
        row.source = entry.source;
        row.own = entry.own && !entry.uid.empty();
        // One that goes on from the day before, or into the next, says only what happens on this one.
        if (entry.allDay || (entry.start < from && entry.end >= to)) row.about = "All day";
        else if (entry.start < from) row.about = "Until " + clockText(entry.end);
        else if (entry.end > to) row.about = "From " + clockText(entry.start);
        else row.about = clockText(entry.start) + (entry.end > entry.start ? " \u2013 " + clockText(entry.end) : "");
        if (!entry.place.empty()) row.about += "  \u00b7  " + entry.place;
        else if (!entry.own) row.about += "  \u00b7  " + entry.calendar;
        view.rows.push_back(std::move(row));
    }
    return view;
}

// Reminders of what is about to start.
void App::checkAgenda() {
    if (!agenda_) return;
    for (const Agenda::Reminder& reminder : agenda_->takeReminders(Settings::get().eventReminder())) {
        const Agenda::Entry& entry = reminder.entry;
        const std::int64_t minutes = (reminder.left + 30) / 60;
        std::string when;
        if (entry.allDay) {
            when = spokenTime(civilOf(entry.start), civilOf(entry.end), true, civilOf(std::time(nullptr)));
        } else {
            when = minutes < 1 ? "Now" : minutes == 1 ? "In a minute" : minutes < 60 ? std::format("In {} minutes", minutes)
                   : minutes < 24 * 60 ? std::format("In {} h", minutes / 60) + (minutes % 60 ? std::format(" {} min", minutes % 60) : "") : "";
            const std::string at = minutes < 24 * 60 ? clockText(entry.start) + (entry.end > entry.start && entry.end - entry.start < 86400 ? " \u2013 " + clockText(entry.end) : "")
                                                     : spokenTime(civilOf(entry.start), civilOf(entry.end), false, civilOf(std::time(nullptr)));
            when += (when.empty() ? "" : "  \u00b7  ") + at;
        }
        if (!entry.place.empty()) when += "  \u00b7  " + entry.place;
        if (!notifications_) {
            showOsd({OsdEvent::Kind::Card, "\U000F00F0", entry.title, when, 0, false, false});
            continue;
        }
        Notification note;
        note.app = "Calendar";
        note.summary = entry.title;
        note.body = when;
        note.icon = notifications_->iconNamed("x-office-calendar");
        if (!note.icon) note.icon = notifications_->iconNamed("office-calendar");
        notifications_->post(std::move(note), 15000);
    }
}

WeatherView App::weatherView() const {
    WeatherView view;
    const Settings& settings = Settings::get();
    if (!weather_ || !settings.weather()) return view;
    const Weather::Report* report = weather_->report();
    if (!report) return view;
    const bool fahrenheit = settings.fahrenheit();
    const auto degrees = [&](double celsius) {
        const long n = std::lround(fahrenheit ? celsius * 9 / 5 + 32 : celsius);
        return (n < 0 ? "\u2212" + std::to_string(-n) : std::to_string(n)) + "\u00b0";
    };
    view.shown = true;
    view.glyph = Weather::glyph(report->code, report->day);
    view.temperature = degrees(report->temperature);
    view.words = Weather::words(report->code);
    if (!report->days.empty())
        view.range = "H " + degrees(report->days.front().high) + " \u00b7 L " + degrees(report->days.front().low);
    view.feels = "Feels like " + degrees(report->feels);
    view.feelsShort = degrees(report->feels);
    view.place = weather_->placeName(settings.nightLatitude(), settings.nightLongitude());
    // The forecast: today and the days after, each with its hours every three hours.
    const auto shown = [&](double celsius) { return static_cast<float>(fahrenheit ? celsius * 9 / 5 + 32 : celsius); };
    const std::time_t now = std::time(nullptr);
    bool first = true;
    for (std::size_t i = 0; i < report->days.size() && view.days.size() < 6; ++i) {
        const Weather::Day& day = report->days[i];
        const std::time_t end = day.date + 26 * 3600;  // safe across a clock change
        if (day.date + 24 * 3600 <= now) continue;     // yesterday, in a report from before midnight
        WeatherView::Day out;
        std::tm local{};
        localtime_r(&day.date, &local);
        char name[16], date[24];
        std::strftime(name, sizeof name, "%a", &local);
        std::strftime(date, sizeof date, "%A %-d %B", &local);
        out.name = first ? "Today" : name;
        out.date = first ? std::string("Today, ") + (date + std::string(date).find(' ') + 1) : date;
        first = false;
        out.glyph = Weather::glyph(day.code, true);
        out.words = Weather::words(day.code);
        out.high = degrees(day.high);
        out.low = degrees(day.low);
        out.rain = day.rain >= 20 ? std::to_string(day.rain) + "%" : "";
        out.highValue = shown(day.high);
        out.lowValue = shown(day.low);
        int firstHour = -1;
        for (const Weather::Hour& hour : report->hours) {
            if (hour.time < day.date || hour.time >= end || out.hours.size() >= 8) continue;
            std::tm at{};
            localtime_r(&hour.time, &at);
            if (at.tm_mday != local.tm_mday || hour.time + 3600 <= now) continue;  // another day, or gone
            if (firstHour < 0) firstHour = at.tm_hour;
            if ((at.tm_hour - firstHour) % 3 != 0) continue;  // every third hour from the first one shown
            char time[8];
            std::strftime(time, sizeof time, "%H:%M", &at);
            out.hours.push_back({time, Weather::glyph(hour.code, hour.day), degrees(hour.temperature),
                                 hour.rain >= 20 ? std::to_string(hour.rain) + "%" : ""});
        }
        view.days.push_back(std::move(out));
    }
    if (!view.days.empty()) {
        view.coldest = view.days.front().lowValue;
        view.warmest = view.days.front().highValue;
        for (const WeatherView::Day& day : view.days) {
            view.coldest = std::min(view.coldest, day.lowValue);
            view.warmest = std::max(view.warmest, day.highValue);
        }
    }
    return view;
}
