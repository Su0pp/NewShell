#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

struct Image;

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

// An .ico holds several sizes: each as a PNG or as an .ico with only that one, the largest first. A PNG or a JPEG that
// is only called .ico is itself; nothing for anything else.
std::vector<std::vector<unsigned char>> picturesOfIco(const std::vector<unsigned char>& bytes);

// The largest picture of an .ico, read here: not every image library knows the older kind. Nothing when it is a PNG
// inside, or damaged. Its id is not set.
std::shared_ptr<Image> imageOfIco(const std::vector<unsigned char>& bytes);

// The largest picture in an .ico that can be read, of either kind, or nothing. Its id is not set.
std::shared_ptr<Image> pictureOfIco(const std::vector<unsigned char>& bytes);
// Fetches a file; what went wrong if it is empty.
std::vector<unsigned char> fetchPicture(const std::string& url, std::string& problem);

// How such a picture is looked for, in words.
std::string steamIconSteps(const std::string& game);

// The same for a given appinfo.vdf: the hash its icon file is named after, or "".
std::string steamIconHash(const std::string& appinfo, const std::string& game);
