// The clock's popup: the month, a day's events and the forecast.
#include "popups.hpp"

using namespace drawing;

namespace {

constexpr float pageTop = 8;     // below the panel's top
constexpr float pageTall = 208;  // the header, the days' names and six weeks; the other pages keep to it
constexpr float cell = calendarWidth / 8;  // week numbers and seven days
constexpr float weekTall = 26;
constexpr float weekMark = 24;  // the circle behind today, and the strip behind the weeks' numbers

constexpr const char* glyphNoEvents = "\U000F00F2";

}  // namespace

namespace drawing {

// How much of something shows: each part appears once the player's row has moved clear of it. With no such row there is
// nothing to clear.
float CalendarPages::clear(const Rect& r) const {
    const float room = b.state.atBottom ? r.y - (at.rowY + item) : at.panel.y + at.panel.height - (rowBottom + item) * at.player - (r.y + r.height);
    return clamp01((room + (1 - at.player) * 1000 + 8) / 16);
}

Box CalendarPages::part(Box box, float strength) {
    return std::move(box).seen([this, strength](const Rect& r) { return (alpha = opacity * clear(r) * strength) > 0.001f; });
}

// By the panel's edge away from the player's row: the top, or on a bottom bar the bottom.
void CalendarPages::place(Box page, float shown) {
    opacity = shown;
    const Rect area{at.left, b.state.atBottom ? b.surfaceHeight - pageTall - pageTop : at.panel.y + pageTop, calendarWidth, pageTall};
    if (opacity > 0.5f) b.scene.hits.push_back({area, {ControlKind::Calendar}});
    page.fit(pageTall);
    page.place(area);
}

// ---- The month ----

// A heading with the way to other months, then the days in a grid with the numbers of their weeks.
void CalendarPages::month(float shown) {
    const auto arrow = [&](ControlKind kind, const char* icon) {
        return roundButton({kind}, item, icon, theme::iconMd, theme::surfaceContainerHighest, theme::onSurface);
    };
    // A newly chosen month slides in from the side and fades up.
    const float shift = 8 * b.ui.monthSlide(), arrived = 1 - clamp01(std::abs(b.ui.monthSlide()));
    Box title = column(words(calendar::month(b.state.today, b.ui.monthOffset()).title, text(theme::weightBold, theme::onSurface, theme::textLg), arrived).grow())
                    .padded(0, -shift, 0, 4 + shift).grow();
    // The way back is only needed when looking elsewhere.
    Box head = row(std::move(title), when(b.ui.monthOffset() != 0, [&] {
                       return chip({ControlKind::MonthToday}, "Today", 52, item - 4, theme::secondaryContainer, theme::onSecondaryContainer, theme::weightBold);
                   }), arrow(ControlKind::MonthPrevious, theme::glyphChevronLeft), arrow(ControlKind::MonthNext, theme::glyphChevronRight))
                   .spaced(spacing).tall(item);

    std::vector<Box> names;
    for (const char* name : {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"})
        names.push_back(words(name, text(theme::weightBold, names.size() < 5 ? theme::onSurfaceVariant : theme::secondary, theme::textSm), 1, false).wide(cell));
    place(column(part(std::move(head)), Box().tall(4), part(row(std::move(names)).padded(0, 0, 0, cell).tall(18)), Box().tall(2), days()), shown);
}

Box CalendarPages::days() {
    const calendar::Month month = calendar::month(b.state.today, b.ui.monthOffset());
    const float shift = 8 * b.ui.monthSlide(), arrived = 1 - clamp01(std::abs(b.ui.monthSlide()));
    std::vector<Box> weeks;
    std::size_t index = 0;
    for (const calendar::Week& week : month.weeks) {
        std::vector<Box> days;
        for (const calendar::Day& one : week.days) {
            days.push_back(day(one, b.state.marks && index < b.state.marks->size() ? &(*b.state.marks)[index] : nullptr).wide(cell));
            ++index;
        }
        Box number = words(std::to_string(week.number), text(week.current ? theme::weightBold : theme::weightText, week.current ? theme::primary : theme::outline, theme::textSm), 1, false);
        weeks.push_back(part(row(std::move(number).wide(cell), row(std::move(days)).padded(0, -shift, 0, shift).grow()).tall(weekTall), arrived));
    }
    // The numbers sit on a tonal strip, which grows with the rows.
    return column(std::move(weeks)).drawn([this](const Rect& r) {
        float from = r.y, to = r.y + r.height;
        if (b.state.atBottom) from = std::max(from, at.rowY + item);
        else to = std::min(to, at.panel.y + at.panel.height - rowBottom - item);
        if (to - from > weekMark) shape({r.x + (cell - weekMark) / 2, from, weekMark, to - from}, weekMark / 2, faded(theme::surfaceContainerHigh, opacity));
    });
}

Box CalendarPages::day(const calendar::Day& cell, const std::vector<int>* marks) {
    const Control control{ControlKind::CalendarDay, std::to_string(cell.date.time_since_epoch().count())};
    const float tint = clamp01(theme::hoverLayer * 1.5f * b.ui.hoverAmount(control) + theme::pressLayer * b.ui.pressAmount(control));
    const float dim = cell.inMonth || cell.today ? 1.0f : 0.32f;
    const theme::Color ink = !cell.today ? theme::onSurface : cell.inMonth ? theme::onPrimary : theme::onPrimaryContainer;
    std::optional<Box> circle;
    if (cell.today) circle = filled(Box(), weekMark / 2, cell.inMonth ? theme::primary : theme::primaryContainer);
    else if (tint > 0.004f) circle = filled(Box(), weekMark / 2, faded(theme::onSurface, tint));
    if (circle) circle->wide(weekMark).tall(weekMark);

    // A dot for each calendar with something on that day.
    std::vector<Box> dots;
    if (marks)
        for (const int source : *marks) dots.push_back(filled(Box(), 1.75f, faded(cell.today ? ink : calendarColour(source), dim)).wide(3.5f));
    const float wide = static_cast<float>(dots.size()) * 5 - 1.5f;
    return stack(std::move(circle), words(std::to_string(cell.number), text(cell.today ? theme::weightBold : theme::weightText, ink), dim, false),
                 when(!dots.empty(), [&] { return column(Box().tall(20), row(std::move(dots)).spaced(1.5f).wide(wide).tall(3.5f)); }))
        .drawn([this, control](const Rect& r) {
            // Not while the popup still opens: on a bottom bar the second click of a double one would land on a day.
            if (alpha > 0.5f && b.ui.clockPopup() > 0.97f) b.scene.hits.push_back({r, control});
        });
}

// ---- The pages that take its place ----

// The way back, and what the page is about.
Box CalendarPages::pageHead(ControlKind back, const std::string& title, float slid, std::optional<Box> right) {
    return part(row(roundButton({back}, item, theme::glyphChevronLeft, theme::iconMd, theme::surfaceContainerHighest, theme::onSurface),
                    column(words(title, text(theme::weightBold, theme::onSurface, theme::textLg), 1 - clamp01(std::abs(slid))).grow()).padded(0, -10 * slid, 0, 10 * slid).grow(),
                    std::move(right))
                    .spaced(10).tall(item));
}

// A day's events.
void CalendarPages::agenda(float shown) {
    const AgendaView& day = b.state.agenda;
    Box head = pageHead(ControlKind::AgendaBack, day.title, 0,
                        roundButton({ControlKind::AgendaAdd}, item, "\U000F0415", theme::iconMd, theme::secondaryContainer, theme::onSecondaryContainer));
    const int all = static_cast<int>(day.rows.size());
    if (all == 0) {
        place(column(std::move(head), Box().tall(56), part(glyph(glyphNoEvents, 26, theme::outline).tall(28)), Box().tall(6),
                     part(words("Nothing planned", text(theme::weightText, theme::onSurfaceVariant), 1, false).tall(20))), shown);
        return;
    }
    const int hidden = b.scene.hiddenEvents = std::max(0, all - agendaRows);
    const int first = std::clamp(b.ui.agendaScroll(), 0, hidden);
    std::vector<Box> events;
    for (const AgendaView::Row& one : day.rows | std::views::drop(first) | std::views::take(agendaRows)) events.push_back(part(event(one)));
    place(column(std::move(head), row(column(std::move(events)).spaced(2).grow(), when(hidden > 0, [&] {
                                          return part(Box([this, all, hidden, first](const Rect& r) {
                                                     const float thumb = r.height * agendaRows / static_cast<float>(all);
                                                     shape({r.x, r.y + (r.height - thumb) * static_cast<float>(first) / static_cast<float>(hidden), r.width, thumb}, 2, faded(theme::outline, alpha));
                                                 }).wide(4));
                                      })).spaced(4)).spaced(14), shown);
}

// One's own can be removed, which asks first.
Box CalendarPages::event(const AgendaView::Row& event) {
    const bool asked = event.own && b.ui.agendaAsked() == event.uid;
    const Control remove{ControlKind::AgendaRemove, event.uid};
    return filled(row(filled(Box(), 2, calendarColour(event.source)).wide(4).tall(26),
                      column(words(event.title, text(theme::weightBold, theme::onSurface)).tall(18), words(event.about, text(theme::weightText, theme::onSurfaceVariant, theme::textSm)).tall(16))
                          .spaced(-1).padded(3, event.own ? 2 : 0, 0, 8).grow(),
                      when(event.own, [&] {
                          return asked ? chip(remove, "Delete?", 64, 26, theme::errorContainer, theme::onErrorContainer, theme::weightBold)
                                       : roundButton(remove, 26, "\U000F01B4", 14, theme::surfaceContainerHigh, theme::onSurfaceVariant);
                      }))
                      .padded(0, event.own ? 6 : 8, 0, 6).tall(40),
                  theme::shapeSm, theme::surfaceContainerHigh);
}

// The days to come, each with its high and low on a shared scale, or one day's hours.
void CalendarPages::forecast(float shown) {
    const WeatherView& sky = b.state.weather;
    if (sky.days.empty()) return;
    const float slide = b.ui.daySlide(), shift = 10 * slide, arrived = 1 - clamp01(std::abs(slide));
    const int chosen = std::clamp(b.ui.forecastDay(), -1, static_cast<int>(sky.days.size()) - 1);
    const WeatherView::Day* one = chosen < 0 ? nullptr : &sky.days[static_cast<std::size_t>(chosen)];
    Box head = pageHead(ControlKind::WeatherBack, one ? one->date : sky.place.empty() ? "Forecast" : sky.place, slide, std::nullopt);
    std::vector<Box> rows;
    if (!one) {
        for (std::size_t i = 0; i < sky.days.size(); ++i) rows.push_back(part(weather(sky.days[i], i, shift), arrived));
        place(column(std::move(head), Box().tall(16), std::move(rows)), shown);
        return;
    }
    if (one->hours.empty()) {
        place(column(std::move(head), Box().tall(24), part(words(chosen == 0 ? "No hours left today" : "No hourly forecast yet", text(theme::weightText, theme::onSurfaceVariant), 1, false).tall(40), arrived)), shown);
        return;
    }
    // Every third hour, in two rows of four.
    constexpr float tile = 60, gap = (calendarWidth - 4 * tile) / 3;
    for (std::size_t i = 0; i < one->hours.size() && i < 8; i += 4) {
        std::vector<Box> four;
        for (const WeatherView::Hour& at : one->hours | std::views::drop(i) | std::views::take(4)) four.push_back(hour(at).wide(tile));
        rows.push_back(part(row(std::move(four)).spaced(gap).padded(0, -shift, 0, shift).tall(76), arrived));
    }
    place(column(std::move(head), column(std::move(rows)).spaced(6)).spaced(18), shown);
}

// The name, the picture, the chance of rain, and the low and high either side of a bar on the week's own scale.
Box CalendarPages::weather(const WeatherView::Day& day, std::size_t index, float shift) {
    const WeatherView& sky = b.state.weather;
    const float span = std::max(1.0f, sky.warmest - sky.coldest);
    const float from = (day.lowValue - sky.coldest) / span, to = (day.highValue - sky.coldest) / span;
    Box range([this, from, to](const Rect& r) {
        shape(r, r.height / 2, faded(theme::surfaceContainerHighest, alpha));
        shape({r.x + from * r.width, r.y, std::max(r.height, (to - from) * r.width), r.height}, r.height / 2, faded(theme::primary, alpha));
    });
    const Control control{ControlKind::WeatherDay, std::to_string(index)};
    const float tint = clamp01(theme::hoverLayer * b.ui.hoverAmount(control) + theme::pressLayer * b.ui.pressAmount(control));
    Box line = row(words(day.name, text(index == 0 ? theme::weightBold : theme::weightText, theme::onSurface, theme::textMd)).wide(48), glyph(day.glyph, 17, theme::primary).wide(24),
                   Box().wide(4), words(day.rain, text(theme::weightBold, theme::tnCyan, theme::textSm)).wide(34),
                   Box().wide(-8),  // both have room for three digits, which they do not need at once
                   words(day.low, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), 1, false).wide(34), Box().wide(4),
                   std::move(range).wide(52).tall(5), Box().wide(4), words(day.high, text(theme::weightBold, theme::onSurface, theme::textSm), 1, false).wide(40));
    line.padded(0, 10, 0, 10).grow().drawn([this, control, tint](const Rect& r) {
        if (tint > 0.01f) shape(r, r.height / 2, faded(theme::onSurface, tint * alpha));
        if (alpha > 0.5f) b.scene.hits.push_back({r, control});
    });
    return column(std::move(line)).padded(0, -shift, 1, shift).tall(27);
}

Box CalendarPages::hour(const WeatherView::Hour& hour) {
    return filled(column(words(hour.time, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), 1, false).tall(15), Box().tall(1), glyph(hour.glyph, 19, theme::primary).tall(22),
                         words(hour.temperature, text(theme::weightBold, theme::onSurface, theme::textMd), 1, false).tall(18), when(!hour.rain.empty(), [&] { return words(hour.rain, text(theme::weightBold, theme::tnCyan, 11), 1, false).tall(9); }))
                      .padded(6, 0, 0, 0),
                  theme::shapeMd, theme::surfaceContainerHigh);
}

}  // namespace drawing

theme::Color calendarColour(int source) {
    switch (source % 7) {
        case 0: return theme::primary;
        case 1: return theme::tnOrange;
        case 2: return theme::tnGreen;
        case 3: return theme::secondary;
        case 4: return theme::tnYellow;
        case 5: return theme::tertiary;
        default: return theme::tnRed;
    }
}
