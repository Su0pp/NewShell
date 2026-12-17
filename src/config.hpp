#pragma once

#include <array>
#include <string_view>

// Behaviour settings. Looks live in theme.hpp.
namespace config {

// The version in meson.build.
#ifdef NEWSHELL_VERSION
inline constexpr const char* version = NEWSHELL_VERSION;
#else
inline constexpr const char* version = "unknown";
#endif

// MPRIS players to ignore, matched against the start of the bus name after
// "org.mpris.MediaPlayer2.". Browsers are listed so that web media arrives only
// through Plasma Browser Integration ("plasma-browser-integration"), which knows
// titles and artwork better. playerctld only repeats other players.
inline constexpr std::array<std::string_view, 12> ignoredPlayers = {
    "firefox", "zen",     "librewolf", "floorp", "waterfox", "chromium",
    "chrome",  "brave",   "vivaldi",   "opera",  "edge",     "playerctld"};

// The audio visualizer, which needs the cava program.
inline constexpr bool visualizer = true;
inline constexpr int visualizerBars = 24;  // an even number: cava mirrors stereo
inline constexpr int visualizerRate = 60;  // frames per second

// NEWSHELL_NO_SONG_CARD turns the card that announces a new song off without rebuilding;
// the setting does the same from `:settings`.

// The tray. Icons come from the theme GTK is set to unless one is named here.
inline constexpr std::string_view iconTheme = "";

// The clipboard history (the launcher's `:clip`) needs wl-clipboard; its limits are settings.

}  // namespace config
