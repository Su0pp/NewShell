#pragma once

#include <functional>
#include <string>
#include <vector>

#include "scene.hpp"

// One surface in one state, as the shell could show it.
struct View {
    std::string name;  // "launcher/clipboard 1280"
    float width, height;
    std::function<Scene()> layout;
    bool settled = true;  // nothing is on its way in or out
};

// Every surface in the states that look different, with made-up contents. Shared by the tests that draw them and by
// `scene-tests --dump`.
std::vector<View> allViews();

// A popup on its way in, a picture of it for every frame.
struct Film {
    std::string name;
    std::vector<Scene> frames;
};
std::vector<Film> allFilms(float scale);
