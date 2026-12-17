#pragma once

#include <atomic>
#include <condition_variable>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include <sys/types.h>

// Moving wallpapers, shown by programs that are made for it: still pictures stay with hyprpaper.
//   video (mp4, webm, mkv ...)   mpvpaper, one process for each monitor, which decodes on the GPU when it can
//                                and pauses itself when a window covers it
//   GIF, APNG, animated WebP     awww (called swww before), a daemon that keeps the animation of every monitor
// Both draw on the background layer, above what hyprpaper shows; to go back to a still picture the player is
// stopped, and hyprpaper's picture (put there as before) is what is seen again.
//
// Starting and stopping them takes a while (a big GIF is prepared first), so it is done on a worker thread of
// its own; nothing here blocks the caller.
class Animated {
public:
    enum class Kind { None, Gif, Video, Webp };  // Webp: a .webp, which moves or not; found out when it is played

    // What a file is from its name alone (a .webp is Webp: it may or may not move). Quick.
    static Kind kindByName(const std::string& path);
    // The file is looked at, so a .webp becomes Gif or None. Slow for a big file.
    static Kind kindOf(const std::string& path);

    // A picture of the first moments of a video or GIF, kept in the cache: what hyprpaper shows under the
    // player, and what the thumbnail and the theme colours are made from. posterFile() is only the name;
    // makePoster() makes it when it is not there yet (a video takes ffmpeg; "" when that cannot be done).
    static std::string posterFile(const std::string& path);
    static std::string makePoster(const std::string& path, Kind kind);

    // Outside Hyprland (on niri) still pictures are shown by swaybg, one per output, started and
    // ended here; hyprpaper and hyprctl are for Hyprland only.
    static bool stillsBySwaybg();
    // `wake` is called (from the worker) when there is a message to take. `setStill` puts a still picture
    // on outputs (through hyprpaper); it is called from the worker.
    Animated(std::function<void()> wake, std::function<void(const std::string&, const std::vector<std::string>&)> setStill);
    ~Animated();
    Animated(const Animated&) = delete;
    Animated& operator=(const Animated&) = delete;

    // Shows `path` on the outputs. `stills` is the picture each output shows otherwise (output -> file): awww
    // covers every output while it runs, so the other outputs are handed theirs. `hwdec` is mpv's value for
    // how to decode ("auto-safe", "nvdec", "no" ...).
    void play(Kind kind, const std::string& path, const std::vector<std::string>& outputs,
              const std::map<std::string, std::string>& stills, const std::vector<std::string>& allOutputs,
              const std::string& hwdec);
    // A still picture was put on these outputs: any moving one there stops.
    void stillShown(const std::string& path, const std::vector<std::string>& outputs);
    // Freezes or unfreezes every player (the lock screen, the battery). Immediate.
    void setPaused(bool paused);
    // A message for the person (a program missing, a player that stopped), or "".
    std::string takeProblem();

    // Players left over from an earlier run of the shell that did not stop with it.
    static void killStale();

    // The version of the hyprpaper that is installed as {major, minor, patch}, or {} when it cannot be found out.
    // (The first answer is kept; hyprpaper is asked once.)
    static std::vector<int> hyprpaperVersion();
    // Whether this hyprpaper plays GIFs itself (hyprgraphics 0.8 gave it a GIF decoder). 0.8.4 is the version it
    // was seen to work with; anything older or unknown is not trusted, and awww is used.
    static bool hyprpaperPlaysGifs();

private:
    void run();
    void post(std::function<void()> task);
    void problem(const std::string& text);
    void reapDead();

    // Everything below up to the next comment is used by the worker thread only.
    void doPlayVideo(const std::string& path, const std::vector<std::string>& outputs, const std::map<std::string, std::string>& stills,
                     const std::string& hwdec);
    void doPlayGif(const std::string& path, const std::vector<std::string>& outputs, const std::map<std::string, std::string>& stills,
                   const std::vector<std::string>& allOutputs);
    void doStill(const std::string& path, const std::vector<std::string>& outputs);
    // A still picture where it goes: hyprpaper (through the caller), or swaybg run here (niri).
    void putStill(const std::string& path, const std::vector<std::string>& outputs);
    void doSwaybg(const std::string& path, const std::vector<std::string>& outputs);
    std::map<std::string, pid_t> swaybg_;  // output -> swaybg holding its still picture
    void doPlayWebp(const std::string& path, const std::vector<std::string>& outputs, const std::map<std::string, std::string>& stills,
                    const std::vector<std::string>& allOutputs);
    bool ensureDaemon(const std::map<std::string, std::string>& stills, const std::vector<std::string>& allOutputs);
    bool daemonAlive();
    void stopDaemon();
    void stopVideo(const std::string& output);
    bool showOnDaemon(const std::vector<std::string>& outputs, const std::string& path, std::string* said = nullptr);
    pid_t spawn(const std::vector<std::string>& argv, bool detachedFromOutput);
    static int runTool(const std::vector<std::string>& argv, int seconds, std::string* output);
    void terminate(pid_t pid);
    std::string find(const std::vector<std::string>& names) const;
    bool mpvSupports(const std::string& flag);

    std::map<std::string, pid_t> videos_;  // output -> mpvpaper
    std::set<std::string> gifOutputs_;
    pid_t daemon_ = 0;
    std::string awww_, awwwDaemon_;  // the names found
    std::map<std::string, bool> mpvFlags_;
    std::string mpvHelp_;
    bool mpvHelpRead_ = false;

    std::mutex mutex_;
    std::condition_variable wakeUp_;
    std::deque<std::function<void()>> tasks_;
    std::vector<std::string> problems_;
    std::set<pid_t> pids_;  // every long-lived player, for pausing
    bool paused_ = false;
    bool stopping_ = false;
    std::function<void()> wake_;
    std::function<void(const std::string&, const std::vector<std::string>&)> setStill_;
    std::atomic<bool> used_{false};  // a moving wallpaper was asked for at some time
    std::thread worker_;
};
