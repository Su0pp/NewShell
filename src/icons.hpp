#pragma once

#include <chrono>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include "art.hpp"
#include "theme.hpp"

// Finds, decodes and combines the small icons that other programs name or send.
// Everything returned is a square picture; nullptr means "no usable icon".
class Icons {
public:
    // The theme is searched first; empty takes the one GTK is set to.
    // `size` is the largest size they are made in, in pixels.
    explicit Icons(std::string theme = "", int size = 64);

    // An icon by theme name or absolute path. `extra` is a program's own icon
    // folder, searched first. Names ending in "-symbolic" take the bar's text
    // colour.
    std::shared_ptr<Image> named(const std::string& name, const std::string& extra = "");

    const std::string& theme() const { return theme_; }

private:
    struct Directory {
        std::string path;  // below the theme's folder
        int size = 0, minimum = 0, maximum = 0, threshold = 2;
        enum class Type { Fixed, Scalable, Threshold } type = Type::Threshold;
    };
    struct Theme {
        std::vector<std::string> roots;  // the folders that hold it
        std::vector<Directory> directories;
        std::vector<std::string> inherits;
        // The folders that exist, the size nearest to the wanted one first, each with its "/".
        std::vector<std::string> folders;
    };

    const Theme& load(const std::string& name);
    // The theme, what it inherits from and the fallbacks, in search order.
    std::vector<const Theme*> chain();
    std::string find(const std::string& name);
    std::string search(const std::string& name);
    std::string findIn(const Theme& theme, const std::string& name) const;
    void listFolders(Theme& theme) const;

    std::string theme_;
    int size_;
    std::vector<std::string> bases_;  // folders that contain themes
    std::map<std::string, Theme> themes_;
    std::chrono::steady_clock::time_point listed_{};  // when the themes' folders were looked at
    std::map<std::string, std::string> found_;  // name to path, "" = nowhere
};

// Below this many pixels a picture is too small to be a large icon.
constexpr int smallestLarge = 48;

// The icons of applications, found by the name a window gives itself (its class
// or app id) through the desktop entries installed on the system.
class AppIcons {
public:
    explicit AppIcons(std::string theme = "", int size = 64) : icons_(std::move(theme), size), size_(size) {}

    // nullptr when the app has no icon we can find.
    // `pid` (0 when unknown) lets a Steam game be found by the game's id, which Steam puts in
    // the environment of the game and of what it starts.
    // With `note`, the steps are written there (for `NewShell icon`).
    std::shared_ptr<const Image> forApp(const std::string& appId, int pid = 0, std::string* note = nullptr);

private:
    // Reads the desktop entries again.
    void scan();
    std::shared_ptr<const Image> look(const std::string& appId, const std::string& key);
    std::shared_ptr<const Image> steamGame(const std::string& id, std::string* note = nullptr);
    std::shared_ptr<const Image> byProcess(int pid, std::string* note = nullptr);

    Icons icons_;
    int size_;
    std::map<std::string, std::string> iconOf_;  // lowercase id to icon name
    std::map<std::string, std::string> looseIconOf_;  // by an entry's Name and program: a weaker match
    std::map<std::string, std::shared_ptr<const Image>> found_;
    std::map<std::string, std::chrono::steady_clock::time_point> missed_;
    std::chrono::steady_clock::time_point scanned_{};
};

// A picture file's bytes, scaled to fit.
std::shared_ptr<Image> iconFromBytes(const std::vector<unsigned char>& bytes, bool svg = false);
// Pixels as StatusNotifierItem sends them: rows of ARGB, most significant byte
// first, not premultiplied.
std::shared_ptr<Image> iconFromArgb(const unsigned char* data, std::size_t length, int width,
                                    int height);
// Puts a smaller icon over the bottom right corner.
void addOverlay(Image& icon, const Image& overlay);
// Puts a dot over the top right corner.
void addDot(Image& icon, const theme::Color& color);
