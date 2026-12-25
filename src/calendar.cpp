#include "calendar.hpp"

namespace calendar {

using namespace std::chrono;

int isoWeek(sys_days day) {
    // A week belongs to the year its Thursday is in.
    const sys_days thursday = day + days{4 - static_cast<int>(weekday{day}.iso_encoding())};
    const sys_days newYear = year_month_day{thursday}.year() / January / 1;
    return static_cast<int>((thursday - newYear).count() / 7) + 1;
}

Month month(year_month_day today, int offset) {
    static constexpr const char* names[] = {"January",   "February", "March",    "April",
                                            "May",       "June",     "July",     "August",
                                            "September", "October",  "November", "December"};
    const year_month shown = year_month{today.year(), today.month()} + months{offset};
    const sys_days first = shown / day{1};
    // The Monday on or before the first.
    sys_days date = first - days{weekday{first}.iso_encoding() - 1};

    Month result;
    result.title = std::string(names[static_cast<unsigned>(shown.month()) - 1]) + ' ' +
                   std::to_string(static_cast<int>(shown.year()));
    for (Week& week : result.weeks) {
        week.number = isoWeek(date);
        for (Day& cell : week.days) {
            const year_month_day parts{date};
            cell.number = static_cast<int>(static_cast<unsigned>(parts.day()));
            cell.inMonth = parts.year() / parts.month() == shown;
            cell.today = parts == today;
            cell.date = date;
            week.current |= cell.today;
            date += days{1};
        }
    }
    return result;
}

}  // namespace calendar
