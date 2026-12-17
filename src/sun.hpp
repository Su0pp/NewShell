#pragma once

#include <chrono>
#include <optional>

// Where the sun is, for night mode: from a place's latitude and longitude (degrees, east
// positive) and the time, with the usual NOAA approximations (a minute or two is the best
// this can do, which is plenty for a screen tint).
namespace sun {

using Clock = std::chrono::system_clock;

// The sun's height above the horizon in degrees, atmosphere's bending included for the edge:
// zero is the usual definition of sunrise and sunset.
double elevation(Clock::time_point when, double latitude, double longitude);
// Is the sun below the horizon?
bool isNight(Clock::time_point when, double latitude, double longitude);
// The next sunrise or sunset after `when`, if there is one within two days (there is none
// under a polar day or night).
std::optional<Clock::time_point> nextChange(Clock::time_point when, double latitude, double longitude);

}  // namespace sun
