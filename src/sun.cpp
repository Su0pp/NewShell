#include "sun.hpp"

#include <cmath>
#include <numbers>

namespace sun {

namespace {

constexpr double rad(double degrees) { return degrees * std::numbers::pi / 180.0; }
constexpr double deg(double radians) { return radians * 180.0 / std::numbers::pi; }
// The sun's upper edge touching the horizon, refraction included.
constexpr double horizon = -0.833;

}  // namespace

double elevation(Clock::time_point when, double latitude, double longitude) {
    const double seconds = std::chrono::duration<double>(when.time_since_epoch()).count();
    const double julianDay = seconds / 86400.0 + 2440587.5;
    const double t = (julianDay - 2451545.0) / 36525.0;  // Julian centuries
    // The sun's position (NOAA's spreadsheet).
    const double meanLongitude = std::fmod(280.46646 + t * (36000.76983 + t * 0.0003032), 360.0);
    const double meanAnomaly = 357.52911 + t * (35999.05029 - 0.0001537 * t);
    const double eccentricity = 0.016708634 - t * (0.000042037 + 0.0000001267 * t);
    const double centre = std::sin(rad(meanAnomaly)) * (1.914602 - t * (0.004817 + 0.000014 * t)) +
                          std::sin(rad(2 * meanAnomaly)) * (0.019993 - 0.000101 * t) +
                          std::sin(rad(3 * meanAnomaly)) * 0.000289;
    const double trueLongitude = meanLongitude + centre;
    const double apparent = trueLongitude - 0.00569 - 0.00478 * std::sin(rad(125.04 - 1934.136 * t));
    const double obliquityMean =
        23.0 + (26.0 + (21.448 - t * (46.815 + t * (0.00059 - t * 0.001813))) / 60.0) / 60.0;
    const double obliquity = obliquityMean + 0.00256 * std::cos(rad(125.04 - 1934.136 * t));
    const double declination = deg(std::asin(std::sin(rad(obliquity)) * std::sin(rad(apparent))));
    const double y = std::pow(std::tan(rad(obliquity / 2)), 2);
    const double equation =
        4 * deg(y * std::sin(2 * rad(meanLongitude)) - 2 * eccentricity * std::sin(rad(meanAnomaly)) +
                4 * eccentricity * y * std::sin(rad(meanAnomaly)) * std::cos(2 * rad(meanLongitude)) -
                0.5 * y * y * std::sin(4 * rad(meanLongitude)) -
                1.25 * eccentricity * eccentricity * std::sin(2 * rad(meanAnomaly)));  // minutes
    const double minutesOfDay = std::fmod(seconds / 60.0, 1440.0);
    const double trueSolarTime = std::fmod(minutesOfDay + equation + 4 * longitude + 1440.0 * 2, 1440.0);
    const double hourAngle = trueSolarTime / 4 < 0 ? trueSolarTime / 4 + 180 : trueSolarTime / 4 - 180;
    const double cosZenith = std::sin(rad(latitude)) * std::sin(rad(declination)) +
                             std::cos(rad(latitude)) * std::cos(rad(declination)) * std::cos(rad(hourAngle));
    return 90.0 - deg(std::acos(std::clamp(cosZenith, -1.0, 1.0)));
}

bool isNight(Clock::time_point when, double latitude, double longitude) {
    return elevation(when, latitude, longitude) < horizon;
}

std::optional<Clock::time_point> nextChange(Clock::time_point when, double latitude, double longitude) {
    using namespace std::chrono_literals;
    const bool now = isNight(when, latitude, longitude);
    // Walk forward in steps that cannot skip a whole night or day, then narrow down.
    constexpr auto step = 5min;
    auto before = when;
    for (auto at = when + step; at <= when + 48h; at += step) {
        if (isNight(at, latitude, longitude) != now) {
            auto low = before, high = at;
            while (high - low > 1s) {
                const auto middle = low + (high - low) / 2;
                (isNight(middle, latitude, longitude) == now ? low : high) = middle;
            }
            return high;
        }
        before = at;
    }
    return std::nullopt;
}

}  // namespace sun
