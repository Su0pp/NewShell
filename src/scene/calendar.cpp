// The clock's popup: the month, a day's events and the forecast.
#include "builder.hpp"

#include "../calendar.hpp"

using namespace drawing;

namespace drawing {

// The calendar popup's month: a header with navigation, then week numbers and
// days in a grid. `shown` is the panel on screen, `rowY` the player row's top.
void Builder::month(const Rect& shown, float left, float rowY, float opacity, float withPlayer) {
    constexpr float width = calendarWidth;
    constexpr float column = width / 8;  // week numbers and seven days
    constexpr float header = 8;          // tops, below the panel's top
    constexpr float names = 40;
    constexpr float grid = 60;
    constexpr float rowHeight = 26;
    constexpr float mark = 24;  // the circle behind today
    constexpr float bottom = grid + 6 * rowHeight;

    const calendar::Month shownMonth = calendar::month(state.today, ui.monthOffset());
    // Like the card, it stays by the panel's edge away from the player row: the
    // top, or on a bottom bar the bottom.
    const float top = state.atBottom ? surfaceHeight - bottom - header : shown.y;
    // Each part appears once the player row has moved clear of it.
    const auto visible = [&](float from, float tall) {
        const float room = state.atBottom
                               ? top + from - (rowY + item)
                               : shown.height - (rowBottom + item) * withPlayer - (from + tall);
        // With no player row there is nothing to clear.
        return opacity * clamp01((room + (1 - withPlayer) * 1000 + 8) / 16);
    };
    // A newly chosen month slides in from the side and fades up.
    const float slide = ui.monthSlide();
    const float shift = 8 * slide;  // within the panel's padding
    const float arrived = 1 - clamp01(std::abs(slide));

    if (opacity > 0.5f) {
        scene.hits.push_back(
            {{left, top + header, width, bottom - header}, {ControlKind::Calendar}});
    }

    label({left + 4 + shift, top + header, 132, item}, shownMonth.title,
          text(theme::weightBold, theme::onSurface, theme::textLg),
          visible(header, item) * arrived, true);

    const auto roundButton = [&](const Control& control, const Rect& rect, float resting,
                                 theme::Color color, theme::Color content) {
        const float alpha = visible(header, item);
        const float radius = pressedRadius(control, resting, theme::shapeSm);
        if (alpha > 0.5f) {
            buttonOnScreen(control, rect, radius, faded(color, alpha), content);
        } else {
            shapeOnScreen(rect, radius, faded(color, alpha));
        }
        return alpha;
    };
    const auto arrow = [&](ControlKind kind, float x, const char* glyph) {
        const Rect rect{x, top + header, item, item};
        const float alpha = roundButton({kind}, rect, full, theme::surfaceContainerHighest,
                                        theme::onSurface);
        label(rect, glyph, icon(theme::onSurface), alpha);
    };
    arrow(ControlKind::MonthPrevious, left + width - 2 * item - spacing,
          theme::glyphChevronLeft);
    arrow(ControlKind::MonthNext, left + width - item, theme::glyphChevronRight);
    // The way back, only needed when looking elsewhere.
    if (ui.monthOffset() != 0) {
        const Rect rect{left + width - 2 * item - spacing - 56, top + header + 2, 52, item - 4};
        const float alpha = roundButton({ControlKind::MonthToday}, rect, (item - 4) / 2,
                                        theme::secondaryContainer, theme::onSecondaryContainer);
        label(rect, "Today",
              text(theme::weightBold, theme::onSecondaryContainer, theme::textSm), alpha);
    }

    static constexpr const char* dayNames[] = {"Mo", "Tu", "We", "Th", "Fr", "Sa", "Su"};
    for (int day = 0; day < 7; ++day) {
        const theme::Color color = day < 5 ? theme::onSurfaceVariant : theme::secondary;
        label({left + (day + 1) * column, top + names, column, 18}, dayNames[day],
              text(theme::weightBold, color, theme::textSm), visible(names, 18));
    }

    // Week numbers sit on a tonal strip, which grows with the rows.
    float stripTop = top + grid;
    float stripEnd = top + bottom;
    if (state.atBottom) {
        stripTop = std::max(stripTop, rowY + item);
    } else {
        stripEnd = std::min(stripEnd, shown.y + shown.height - rowBottom - item);
    }
    if (stripEnd - stripTop > mark) {
        shapeOnScreen({left + (column - mark) / 2, stripTop, mark, stripEnd - stripTop}, mark / 2,
                      faded(theme::surfaceContainerHigh, opacity));
    }

    for (int row = 0; row < 6; ++row) {
        const calendar::Week& week = shownMonth.weeks[row];
        const float y = grid + row * rowHeight;
        const float alpha = visible(y, rowHeight);
        if (alpha <= 0) continue;
        label({left, top + y, column, rowHeight}, std::to_string(week.number),
              text(week.current ? theme::weightBold : theme::weightText,
                   week.current ? theme::primary : theme::outline, theme::textSm),
              alpha * arrived);

        for (int day = 0; day < 7; ++day) {
            const calendar::Day& cell = week.days[day];
            const Rect box{left + (day + 1) * column + shift, top + y, column, rowHeight};
            const Control control{ControlKind::CalendarDay, std::to_string(cell.date.time_since_epoch().count())};
            // Not while the popup still opens: on a bottom bar the second click of a double one would land on a day.
            if (alpha * arrived > 0.5f && ui.clockPopup() > 0.97f) scene.hits.push_back({box, control});
            if (const float tint = clamp01(theme::hoverLayer * 1.5f * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control)); tint > 0.004f && !cell.today)
                shapeOnScreen({box.x + (column - mark) / 2, box.y + (rowHeight - mark) / 2, mark, mark}, mark / 2, faded(theme::onSurface, tint * alpha * arrived));
            if (cell.today) {
                shapeOnScreen({box.x + (column - mark) / 2, box.y + (rowHeight - mark) / 2, mark,
                               mark},
                              mark / 2,
                              faded(cell.inMonth ? theme::primary : theme::primaryContainer,
                                    alpha * arrived));
            }
            const theme::Color color =
                !cell.today ? theme::onSurface
                : cell.inMonth ? theme::onPrimary
                               : theme::onPrimaryContainer;
            const float dim = cell.inMonth || cell.today ? 1.0f : 0.32f;
            label(box, std::to_string(cell.number),
                  text(cell.today ? theme::weightBold : theme::weightText, color),
                  alpha * arrived * dim);
            // A dot for each calendar with something on that day.
            const auto at = static_cast<std::size_t>(row * 7 + day);
            if (state.marks && at < state.marks->size()) {
                const std::vector<int>& marks = (*state.marks)[at];
                constexpr float dot = 3.5f, apart = 1.5f;
                float x = box.x + (column - static_cast<float>(marks.size()) * (dot + apart) + apart) / 2;
                for (const int source : marks) {
                    shapeOnScreen({x, box.y + rowHeight - 6, dot, dot}, dot / 2, faded(cell.today ? color : calendarColour(source), alpha * arrived * dim));
                    x += dot + apart;
                }
            }
        }
    }
}

// A day's events in the calendar popup. It keeps to the month's box, like the forecast.
void Builder::agenda(const Rect& shown, float left, float rowY, float opacity, float withPlayer) {
    constexpr float width = calendarWidth, header = 8, bottom = 60 + 6 * 26;
    constexpr float rowTop = 50, rowHeight = 40, gap = 2;
    if (opacity <= 0.001f) return;
    const float top = state.atBottom ? surfaceHeight - bottom - header : shown.y;
    const auto visible = [&](float from, float tall) {
        const float room = state.atBottom ? top + from - (rowY + item)
                                          : shown.height - (rowBottom + item) * withPlayer - (from + tall);
        return opacity * clamp01((room + (1 - withPlayer) * 1000 + 8) / 16);
    };
    const AgendaView& day = state.agenda;
    if (opacity > 0.5f) scene.hits.push_back({{left, top + header, width, bottom - header}, {ControlKind::Calendar}});
    const float headerAlpha = visible(header, item);
    const auto round = [&](ControlKind kind, float x, const char* glyph, theme::Color fill, theme::Color content) {
        const Control control{kind};
        const Rect rect{x, top + header, item, item};
        if (headerAlpha > 0.5f) buttonOnScreen(control, rect, pressedRadius(control, full, theme::shapeSm), faded(fill, headerAlpha), content);
        else shapeOnScreen(rect, full, faded(fill, headerAlpha));
        label(rect, glyph, icon(content), headerAlpha);
    };
    round(ControlKind::AgendaBack, left, theme::glyphChevronLeft, theme::surfaceContainerHighest, theme::onSurface);
    round(ControlKind::AgendaAdd, left + width - item, "\U000F0415", theme::secondaryContainer, theme::onSecondaryContainer);
    label({left + item + 10, top + header, width - 2 * item - 16, item}, day.title, text(theme::weightBold, theme::onSurface, theme::textLg), headerAlpha, true);

    const int all = static_cast<int>(day.rows.size());
    if (all == 0) {
        label({left, top + 92, width, 28}, "\U000F00F2", TextStyle{theme::fontIcon, 26, 400, theme::outline, true}, visible(92, 28));
        label({left, top + 126, width, 20}, "Nothing planned", text(theme::weightText, theme::onSurfaceVariant), visible(126, 20));
        return;
    }
    scene.hiddenEvents = std::max(0, all - agendaRows);
    const int first = std::clamp(ui.agendaScroll(), 0, scene.hiddenEvents);
    const float room = width - (scene.hiddenEvents ? 8 : 0);
    for (int i = 0; i < agendaRows && first + i < all; ++i) {
        const AgendaView::Row& event = day.rows[static_cast<std::size_t>(first + i)];
        const float y = rowTop + static_cast<float>(i) * (rowHeight + gap);
        const float alpha = visible(y, rowHeight);
        if (alpha <= 0.001f) continue;
        const Rect row{left, top + y, room, rowHeight};
        shapeOnScreen(row, theme::shapeSm, faded(theme::surfaceContainerHigh, alpha));
        shapeOnScreen({row.x + 6, row.y + 7, 4, rowHeight - 14}, 2, faded(calendarColour(event.source), alpha));
        const bool asked = event.own && ui.agendaAsked() == event.uid;
        const float button = asked ? 64 : 26;
        const float words = room - 18 - (event.own ? button + 8 : 8);
        label({row.x + 18, row.y + 3, words, 18}, event.title, text(theme::weightBold, theme::onSurface), alpha, true);
        label({row.x + 18, row.y + 20, words, 16}, event.about, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha, true);
        if (!event.own) continue;
        const Control control{ControlKind::AgendaRemove, event.uid};
        const Rect rect{row.x + room - button - 6, row.y + 7, button, 26};
        const theme::Color fill = asked ? theme::errorContainer : theme::surfaceContainerHigh;
        const theme::Color content = asked ? theme::onErrorContainer : theme::onSurfaceVariant;
        if (alpha > 0.5f) buttonOnScreen(control, rect, 13, faded(fill, alpha), content);
        else shapeOnScreen(rect, 13, faded(fill, alpha));
        if (asked) label(rect, "Delete?", text(theme::weightBold, content, theme::textSm), alpha);
        else label(rect, "\U000F01B4", TextStyle{theme::fontIcon, 14, 400, content, true}, alpha);
    }
    if (scene.hiddenEvents) {
        const float tall = agendaRows * (rowHeight + gap) - gap;
        const float thumb = tall * agendaRows / static_cast<float>(all);
        const float at = (tall - thumb) * static_cast<float>(first) / static_cast<float>(scene.hiddenEvents);
        shapeOnScreen({left + width - 4, top + rowTop + at, 4, thumb}, 2, faded(theme::outline, visible(rowTop, tall)));
    }
}

// The forecast in the calendar popup: the days, each with its high and low on a shared scale, or one
// day's hours. It keeps to the month's box, so the popup does not change size.
void Builder::forecast(const Rect& shown, float left, float rowY, float opacity, float withPlayer) {
    constexpr float width = calendarWidth;
    constexpr float header = 8;
    constexpr float bottom = 60 + 6 * 26;  // as tall as the month
    const WeatherView& sky = state.weather;
    if (sky.days.empty() || opacity <= 0.001f) return;
    const float top = state.atBottom ? surfaceHeight - bottom - header : shown.y;
    const auto visible = [&](float from, float tall) {
        const float room = state.atBottom ? top + from - (rowY + item)
                                          : shown.height - (rowBottom + item) * withPlayer - (from + tall);
        return opacity * clamp01((room + (1 - withPlayer) * 1000 + 8) / 16);
    };
    const float slide = ui.daySlide();
    const float shift = 10 * slide;
    const float arrived = 1 - clamp01(std::abs(slide));
    const int chosen = std::clamp(ui.forecastDay(), -1, static_cast<int>(sky.days.size()) - 1);

    if (opacity > 0.5f) scene.hits.push_back({{left, top + header, width, bottom - header}, {ControlKind::Calendar}});

    // The way back, and what is shown.
    const Control back{ControlKind::WeatherBack};
    const Rect backRect{left, top + header, item, item};
    const float headerAlpha = visible(header, item);
    if (headerAlpha > 0.5f) {
        buttonOnScreen(back, backRect, pressedRadius(back, full, theme::shapeSm),
                       faded(theme::surfaceContainerHighest, headerAlpha), theme::onSurface);
    } else {
        shapeOnScreen(backRect, full, faded(theme::surfaceContainerHighest, headerAlpha));
    }
    label(backRect, theme::glyphChevronLeft, icon(theme::onSurface), headerAlpha);
    const std::string title = chosen < 0 ? (sky.place.empty() ? std::string("Forecast") : sky.place)
                                         : sky.days[static_cast<std::size_t>(chosen)].date;
    label({left + item + 10 + shift, top + header, width - item - 10, item}, title,
          text(theme::weightBold, theme::onSurface, theme::textLg), headerAlpha * arrived, true);

    if (chosen < 0) {
        // One row a day: the name, the picture, the chance of rain, and the low and high either
        // side of a bar placed on the week's own scale.
        constexpr float rowTop = 52, rowHeight = 27;
        const float span = std::max(1.0f, sky.warmest - sky.coldest);
        constexpr float barLeft = 150, barWidth = 52;
        for (std::size_t i = 0; i < sky.days.size(); ++i) {
            const WeatherView::Day& day = sky.days[i];
            const float y = rowTop + static_cast<float>(i) * rowHeight;
            const float alpha = visible(y, rowHeight) * arrived;
            if (alpha <= 0.001f) continue;
            const Rect row{left + shift, top + y, width, rowHeight - 1};
            const Control control{ControlKind::WeatherDay, std::to_string(i)};
            const float tint = clamp01(theme::hoverLayer * ui.hoverAmount(control) + theme::pressLayer * ui.pressAmount(control));
            if (tint > 0.01f) shapeOnScreen(row, row.height / 2, faded(theme::onSurface, tint * alpha));
            if (alpha > 0.5f) scene.hits.push_back({row, control});
            label({row.x + 10, row.y, 50, row.height}, day.name,
                  text(i == 0 ? theme::weightBold : theme::weightText, theme::onSurface, theme::textMd), alpha, true);
            label({row.x + 58, row.y, 24, row.height}, day.glyph, TextStyle{theme::fontIcon, 17, 400, theme::primary, true},
                  alpha);
            label({row.x + 86, row.y, 34, row.height}, day.rain, text(theme::weightBold, theme::tnCyan, theme::textSm),
                  alpha, true);
            label({row.x + 112, row.y, 34, row.height}, day.low, text(theme::weightText, theme::onSurfaceVariant, theme::textSm),
                  alpha, false);
            const Rect track{row.x + barLeft, row.y + row.height / 2 - 2.5f, barWidth, 5};
            shapeOnScreen(track, 2.5f, faded(theme::surfaceContainerHighest, alpha));
            const float from = (day.lowValue - sky.coldest) / span, to = (day.highValue - sky.coldest) / span;
            const Rect fill{track.x + from * barWidth, track.y, std::max(5.0f, (to - from) * barWidth), 5};
            shapeOnScreen(fill, 2.5f, faded(theme::primary, alpha));
            label({row.x + barLeft + barWidth + 4, row.y, 40, row.height}, day.high,
                  text(theme::weightBold, theme::onSurface, theme::textSm), alpha, false);
        }
        return;
    }

    // One day: its hours, every third one, in two rows of four.
    const WeatherView::Day& day = sky.days[static_cast<std::size_t>(chosen)];
    if (day.hours.empty()) {
        label({left, top + 60, width, 40}, chosen == 0 ? "No hours left today" : "No hourly forecast yet", text(theme::weightText, theme::onSurfaceVariant),
              visible(60, 40) * arrived);
        return;
    }
    constexpr float tileWidth = 60, tileHeight = 76, gap = (width - 4 * tileWidth) / 3;
    for (std::size_t i = 0; i < day.hours.size() && i < 8; ++i) {
        const WeatherView::Hour& hour = day.hours[i];
        const float y = 54 + static_cast<float>(i / 4) * (tileHeight + 6);
        const float alpha = visible(y, tileHeight) * arrived;
        if (alpha <= 0.001f) continue;
        const Rect tile{left + shift + static_cast<float>(i % 4) * (tileWidth + gap), top + y, tileWidth, tileHeight};
        shapeOnScreen(tile, theme::shapeMd, faded(theme::surfaceContainerHigh, alpha));
        label({tile.x, tile.y + 6, tile.width, 15}, hour.time, text(theme::weightText, theme::onSurfaceVariant, theme::textSm), alpha);
        label({tile.x, tile.y + 22, tile.width, 22}, hour.glyph, TextStyle{theme::fontIcon, 19, 400, theme::primary, true}, alpha);
        label({tile.x, tile.y + 44, tile.width, 18}, hour.temperature, text(theme::weightBold, theme::onSurface, theme::textMd), alpha);
        if (!hour.rain.empty())
            label({tile.x, tile.y + 60, tile.width, 13}, hour.rain, text(theme::weightBold, theme::tnCyan, 11), alpha);
    }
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
