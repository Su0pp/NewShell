#pragma once

#include <map>
#include <string>
#include <vector>

// How the login screen looks: the shell writes it, and the login screen, which runs as somebody else, reads it.
namespace greeter {

// Where the shell puts how the login screen looks, and where that keeps who logged in last.
std::string folder();

// What the shell writes there: the colours, and a copy of each monitor's wallpaper ("" for the others).
struct Look {
    std::vector<float> colours;
    std::map<std::string, std::string> wallpapers;
};
Look readLook();
// The same in one piece, for a preview: its wallpapers are where they are.
std::string asText(const Look& look);
Look lookFrom(const std::string& text);
// Copies what changed. Does nothing when the login screen has not been set up. Slow for a big picture.
void writeLook(const Look& look);
bool wantsLook();

}  // namespace greeter
