#include "wm.hpp"

#include <cstdio>

#include "hyprland.hpp"
#include "niri.hpp"

std::unique_ptr<WindowManager> WindowManager::connect() {
    if (auto hyprland = Hyprland::connect()) return hyprland;
    if (auto niri = Niri::connect()) return niri;
    std::fprintf(stderr, "not running under Hyprland or niri: workspaces and windows are hidden\n");
    return nullptr;
}
