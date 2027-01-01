#pragma once

#include <string>
#include <vector>

#include "look.hpp"

class Wallpapers;

// The shell's side of the login screen: `NewShell greeter preview`, `setup` and the like, and how it is to look.
namespace greeter {

bool isCommand(int argc, char** argv);
int run(int argc, char** argv);

// The colours of now, and the wallpapers of these monitors.
Look lookOf(Wallpapers& wallpapers, std::vector<std::string> monitors);

}  // namespace greeter
