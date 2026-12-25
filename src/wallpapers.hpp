#pragma once

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "animated.hpp"
#include "art.hpp"
#include "palette.hpp"

// One picture of the wallpaper folder.
struct Wallpaper {
    std::string path;
    std::string name;  // the file name without folder and extension
    std::uintmax_t bytes = 0;
    int width = 0;  // of the picture itself; 0 until its thumbnail has been made
    int height = 0;
};

// The wallpaper folder, thumbnails of what is in it, and putting a picture on
// the screen through hyprpaper.
class Wallpapers {
public:
    Wallpapers();
    ~Wallpapers();
    Wallpapers(const Wallpapers&) = delete;
    Wallpapers& operator=(const Wallpapers&) = delete;

    // Becomes readable when a thumbnail has been made.
    int fd() const { return event_; }
    // Call when fd() is readable. True if a new thumbnail is available.
    bool collect();

    // Looks in the folder again.
    void reload();
    const std::string& folder() const { return folder_; }
    const std::vector<Wallpaper>& files() const { return files_; }
    // The thumbnail (16:10, cut from the middle), or nullptr while it is made. The first
    // call for a picture starts making it, and the latest request goes first.
    std::shared_ptr<const Image> thumbnail(std::size_t index);
    // Lets the decoded thumbnails go but the `keep` most recently shown (they come back from the disk cache in a
    // moment). For when the switcher has been closed for a while.
    void trimThumbnails(std::size_t keep);

    // Shows a picture on one monitor, or on all of them when `monitor` is empty. The choice
    // is kept, and put back by restore().
    // `follow` says whether the colour theme follows this picture (not when putting back what was
    // chosen before: the theme remembers its own).
    void apply(const std::string& path, const std::string& monitor, bool follow = true);
    // The names of the monitors that "all monitors" stands for.
    void setMonitors(std::vector<std::string> names) { monitors_ = std::move(names); }
    // The picture a monitor shows, or an empty string when that is not known. Asks
    // hyprpaper, which is quick; called when the switcher opens.
    std::string current(const std::string& monitor);
    // Goes up when another one is chosen.
    unsigned revision() const { return revision_; }
    // Puts back what was chosen last time; called when the shell starts.
    void restore();
    // Reads the choices from the file again and puts them on the screen (after a restore from a backup).
    void reloadState();

    // ---- moving wallpapers (video, GIF) ----
    // Freezes or unfreezes the players: the lock screen, the battery.
    void setPaused(bool paused) { if (animated_) animated_->setPaused(paused); }
    // A message about a player (a program that is missing, one that stopped), or "".
    std::string takeProblem() { return animated_ ? animated_->takeProblem() : std::string(); }

    // ---- the colours of the wallpaper theme ----
    // The theme follows the picture put on a monitor last. Its dominant colour (the "seed") is found on a
    // worker thread, and remembered by file name and time, so a picture seen before costs nothing.
    // Starts following the picture the theme used last time (or, the first time, the first chosen one).
    void startFollowing();
    // Starts finding the seed of a picture. A ready seed is offered at once through takeSeed().
    void followTheme(const std::string& path);
    // Main thread: true, and the newest seed, when there is one not taken yet. fd() becomes readable.
    bool takeSeed(palette::Seed& seed);

private:
    struct Entry {
        std::shared_ptr<const Image> image;
        std::uint64_t lastUse = 0;
        bool queued = false;
    };
    struct Done {
        std::string path;
        std::shared_ptr<const Image> image;
        int width = 0, height = 0;
    };

    void work();
    void warm();
    void seedLoop();
    void loadSeeds();
    void saveSeeds() const;
    std::string preferredPath() const;
    void remember(const std::string& path, const std::string& monitor);
    unsigned revision_ = 1;
    void publishChosen();
    void readState();
    void askHyprpaper();

    int event_ = -1;
    std::string folder_;
    std::string stateFile_;
    std::vector<Wallpaper> files_;
    std::map<std::string, Entry> thumbnails_;  // main thread only
    std::map<std::string, std::string> saved_;  // monitor ("" = all) -> path
    std::vector<std::string> monitors_;          // what "all monitors" covers
    std::map<std::string, std::string> posters_;  // a poster picture's file -> the video or GIF it is of
    std::unique_ptr<Animated> animated_;
    std::map<std::string, std::string> active_; // what hyprpaper reported
    std::map<std::string, std::pair<int, int>> sizes_;  // path -> picture size, once known
    std::uint64_t useCounter_ = 0;

    std::mutex mutex_;  // guards the queues and stopping_
    std::condition_variable wake_;      // for the thumbnail makers
    std::condition_variable warmWake_;  // for the one that works through the folder
    std::deque<std::string> wanted_;
    std::deque<Done> finished_;
    std::vector<std::string> chosen_;  // saved_ as the warming thread may see it; guarded by mutex_
    bool stopping_ = false;
    bool warmAgain_ = false;
    // The wallpaper theme: seeds by picture, with the file's time when it was looked at.
    struct KnownSeed {
        std::int64_t modified = 0;
        palette::Seed seed;
    };
    std::map<std::string, KnownSeed> seeds_;  // main thread only
    std::string themePath_;                    // the picture the theme follows (main thread)
    std::string seedFile_;
    std::string seedWanted_;                   // guarded by mutex_: asked for, not started
    struct SeedDone {
        std::string path;
        std::int64_t modified = 0;
        palette::Seed seed;
    };
    std::optional<SeedDone> seedDone_;         // guarded by mutex_
    std::condition_variable seedWake_;
    std::optional<palette::Seed> seedReady_;   // main thread: not taken yet
    std::thread seeder_;
    std::vector<std::thread> threads_;  // making thumbnails for what is on screen
    std::thread warmer_;                // making the rest, quietly
};
