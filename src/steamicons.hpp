#pragma once

#include <string>
#include <string_view>
#include <vector>

// The pictures of Steam's games. Steam writes shortcuts for them ("steam steam://rungameid/10") but does not always
// install the icon the shortcut names; many then have only Steam's own.

// The game a command starts, or "".
std::string steamGameIn(std::string_view command);

// What to ask ArtLoader for to get a game's own icon, or "" when Steam does not know one. It is found in Steam's
// appinfo.vdf, once for each game.
std::string steamIconUrl(const std::string& game);

// For ArtLoader: where such a picture may lie on this computer, best first, and where it can be fetched from.
struct SteamIconPlaces {
    std::vector<std::string> files, addresses;
    std::string keep;  // a fetched one is kept here
};
SteamIconPlaces steamIconPlaces(const std::string& url);

// An .ico holds several sizes: the largest, as a PNG or as an .ico with only that one. Anything else is unchanged.
std::vector<unsigned char> largestOfIco(std::vector<unsigned char> bytes);

// The same for a given appinfo.vdf: the hash its icon file is named after, or "".
std::string steamIconHash(const std::string& appinfo, const std::string& game);
