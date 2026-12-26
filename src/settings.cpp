#include "settings.hpp"

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

std::string stateHome() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    return state && *state ? std::string(state) : std::string(home ? home : "") + "/.local/state";
}

}  // namespace

Settings& Settings::get() {
    static Settings settings;
    return settings;
}

Settings::Settings(std::string file) {
    defs_ = {
        {"launcherScrollSpeed", "Scroll speed", "How far one mouse-wheel notch scrolls the launcher", 1, 0.25, 4, 0.25, "×"},
        {"clipboardMaxEntries", "Clipboard history size", "Copies kept, pictures included. Lowering it trims the history at once", 500, 50, 5000, 50, ""},
        {"clipboardMaxImages", "Clipboard pictures kept", "How many of those can be pictures; they take the most disk space", 50, 0, 1000, 25, ""},
        {"clipboardMaxLength", "Longest text recorded", "Longer copies are not added to the history", 20000, 1000, 200000, 1000, "bytes"},
        {"notificationSeconds", "Notification time", "How long a notification stays unless the app names its own time", 6, 2, 30, 1, "s"},
        {"volumeStep", "Volume step", "How much one mouse-wheel notch changes a volume", 2, 1, 10, 1, "%"},
        {"showPassiveTrayItems", "Show quiet tray icons", "Tray icons that say they have nothing to report are shown too", 0, 0, 1, 1, ""},
        {"lyricsInBar", "Lyrics in the bar", "The bar's player shows the lyric line being sung (Kaiku, timed lyrics) instead of the song name", 1, 0, 1, 1, ""},
        {"lyricsInPlayers", "Lyrics in the control centre player", "The player in the control centre shows the lyric line being sung under the song name", 1, 0, 1, 1, ""},
        {"lockLyrics", "Lyrics on the lock screen", "The player on the lock screen shows the lyrics: the line being sung large, with the lines around it", 1, 0, 1, 1, ""},
        {"lyricsRoman", "Romanized lyrics", "Lyrics in other scripts (Japanese, Chinese, Korean, Cyrillic) show how they are read in Latin letters under each line, in the player popup and on the lock screen. They come from Kaiku", 1, 0, 1, 1, ""},
        {"mediaArtBackground", "Album art behind the player popup", "The bar's player popup gets the cover, blurred, as its background, like the control centre player", 0, 0, 1, 1, ""},
        {"osdVolume", "Volume display", "A bar near the screen's edge shows the volume when it changes, from a key or anything else", 1, 0, 1, 1, ""},
        {"osdDevices", "Device display", "A card near the screen's edge says when a Bluetooth or USB device connects or disconnects", 1, 0, 1, 1, ""},
        {"osdLockKeys", "Lock key display", "A card near the screen's edge shows Caps Lock, Num Lock and Scroll Lock turning on or off", 1, 0, 1, 1, ""},
        {"nightAuto", "Night mode at sunset", "Turns night mode on at sunset and off at sunrise, for the place below, and starts it again if it stops by itself in between. The control centre tile still works until the next sunset or sunrise", 0, 0, 1, 1, ""},
        {"nightLatitude", "Latitude", "For sunrise and sunset; north is positive. Click the number to type it, or use :location 60.17 24.94", 60.17, -90, 90, 0.25, "\u00b0"},
        {"nightLongitude", "Longitude", "For sunrise and sunset; east is positive", 24.94, -180, 180, 0.25, "\u00b0"},
        {"nightTemperature", "Night mode temperature", "The colour temperature of the tint: lower is warmer", 4000, 1000, 6500, 100, "K"},
        {"songCard", "Song card", "A card announces each new song", 1, 0, 1, 1, ""},
        {"captureCopy", "Capture: copy screenshots", "A screenshot is put on the clipboard. The capture bar's Copy button changes this too", 1, 0, 1, 1, ""},
        {"captureSave", "Capture: save screenshots", "A screenshot is saved in Pictures/Screenshots. The capture bar's Save button changes this too", 1, 0, 1, 1, ""},
        {"captureDelay", "Capture: delay", "Seconds to wait after Capture before the screenshot is taken (the screen is then captured live, not from the frozen picture). The bar's timer button steps through 0, 3, 5 and 10", 0, 0, 30, 1, "s"},
        {"captureRecorder", "Recording: program", "Which program records the screen. Automatic uses the first of these that is installed: wf-recorder, wl-screenrec, gpu-screen-recorder, then its Flatpak", 0, 0, 4, 1, "",
         {"Automatic", "GPU Screen Recorder", "wl-screenrec", "wf-recorder", "GPU Screen Recorder (Flatpak)"}},
        {"captureAudioDesktop", "Recording: desktop sound", "Record what the speakers play. The capture bar's Sound button changes this too", 1, 0, 1, 1, ""},
        {"captureAudioMic", "Recording: microphone", "Record the default microphone. The capture bar's Mic button changes this too", 0, 0, 1, 1, ""},
        {"overviewLive", "Overview: live window previews", "The previews in the overview keep moving while it is open, the window you point at fastest. When off, each window is captured once, which is lighter on the GPU", 1, 0, 1, 1, ""},
        {"overviewMonitorOnly", "Overview: current monitor only", "The overview opens showing only the windows and workspaces of the monitor it opens on (Ctrl+M, or the chip beside the search field, switches while it is open)", 0, 0, 1, 1, ""},
        {"overviewThumbnails", "Overview: workspace thumbnails", "The workspace strip shows a picture of each workspace. When off, it shows simple blocks, one per window", 1, 0, 1, 1, ""},
        {"hubSystem", "System monitor in the control centre", "A card with the processor, memory and graphics card (and their temperatures) while the control centre is open. Nothing is sampled while it is closed", 1, 0, 1, 1, ""},
        {"theme", "Colour theme", "Tokyo Night keeps the colours of the palette. Wallpaper takes them from the picture last put on a monitor, and fades to new ones whenever it changes", 0, 0, 1, 1, "", {"Tokyo Night", "Wallpaper"}},
        {"themeChroma", "Wallpaper theme: colourfulness", "How colourful the colours made from the wallpaper are (100 is the normal amount). Only used when the colour theme is Wallpaper", 100, 40, 160, 5, "%"},
        {"wallpaperDecode", "Video wallpaper: decoding", "How video wallpapers are decoded. Automatic lets mpv pick (the graphics card where it can). NVIDIA forces NVDEC. Software uses the processor, which always works but costs more power", 0, 0, 2, 1, "", {"Automatic", "NVIDIA (NVDEC)", "Software"}},
        {"wallpaperGif", "GIF wallpapers: player", "Who plays GIF wallpapers. Automatic uses hyprpaper when it is version 0.8.4 or newer (it plays GIFs itself, with no extra program) and awww otherwise. hyprpaper or awww forces one of them. Animated WebP always uses awww", 0, 0, 2, 1, "", {"Automatic", "hyprpaper", "awww"}},
        {"wallpaperPauseBattery", "Moving wallpapers: pause on battery", "Video and GIF wallpapers freeze while the laptop runs on battery (the picture stays). They also freeze while the screen is locked", 1, 0, 1, 1, ""},
        {"gameModeAuto", "Game mode: start with a fullscreen window", "Game mode switches on by itself while the focused window is fullscreen, and off when it is not. When off, the control centre tile, the command (NewShell toggle game-mode) or a game launcher turns it on. Game mode freezes moving wallpapers, stops the visualizer and shows every animation as a jump", 1, 0, 1, 1, ""},
        {"gameModeNotifications", "Game mode: hold notifications", "While game mode is on, notifications go to the list without a pop-up (critical ones still show); when it ends a card says how many came in", 1, 0, 1, 1, ""},
        {"idleDim", "Idle: dim after", "Minutes without a key press or mouse movement before the screens darken, as a warning. 0: never. Videos, games, caffeine, game mode and recording hold all of these. They do nothing while hypridle or swayidle runs", 10, 0, 240, 1, "min"},
        {"idleLock", "Idle: lock after", "Minutes before the screen locks by itself. 0: never", 15, 0, 240, 1, "min"},
        {"idleScreensOff", "Idle: screens off after", "Minutes before the monitors switch off. 0: never", 20, 0, 240, 1, "min"},
        {"idleScreensOffLocked", "Idle: screens off when locked", "Minutes before the monitors switch off while the screen is locked, when that is sooner. 0: the time above counts", 5, 0, 240, 1, "min"},
        {"idleSleep", "Idle: sleep after", "Minutes before the computer sleeps. 0: never. Playing music holds this one. With an NVIDIA card try systemctl suspend by hand first: waking up needs the driver set up for it (see the README)", 0, 0, 600, 5, "min"},
        {"weather", "Weather", "The weather where your location is (see :location) in the calendar popup and on the lock screen, from Open-Meteo, asked every 20 minutes. When off, nothing is fetched", 1, 0, 1, 1, ""},
        {"weatherUnit", "Weather: temperature unit", "How temperatures are shown", 0, 0, 1, 1, "", {"Celsius", "Fahrenheit"}},
        {"eventReminder", "Calendar: remind before", "Minutes before an event that sets no reminder of its own; one that does keeps to it. 0: no reminders at all", 10, 0, 120, 5, "min"},
        {"brightnessTogether", "Brightness: all monitors together", "The slider sets every monitor at once. When off, only the one the control centre is open on", 1, 0, 1, 1, ""},
        {"driveMount", "Drives: mount when plugged in", "Sticks and cards are mounted as soon as they are plugged in. When off, they are mounted when you open them", 0, 0, 1, 1, ""},
        {"colorFormat", "Colour picker: format", "How a picked colour is copied", 0, 0, 2, 1, "", {"#rrggbb", "rgb()", "hsl()"}},
        {"emojiType", "Emoji: type into the window", "An emoji or symbol picked on :emoji is also typed into the window you were in (needs wtype). When off, it is only copied", 1, 0, 1, 1, ""},
        {"emojiSkinTone", "Emoji: skin tone", "The skin tone of people and hands picked on the :emoji page", 0, 0, 5, 1, "", {"Default (yellow)", "Light", "Medium-light", "Medium", "Medium-dark", "Dark"}},
        {"fileSearch", "Files in the search", "A search in the launcher also finds files and folders in your home folder by name. When off, only the :files page does", 1, 0, 1, 1, ""},
        {"privacyPill", "Microphone and camera in use", "A mark in the bar while an app listens to a microphone or has a camera open. Pointing at it shows which", 1, 0, 1, 1, ""},
        {"phone", "Phone (KDE Connect)", "Your phone in the control centre: its battery, ringing it, and sending it files and the clipboard. Needs KDE Connect here and on the phone, and starts it here once a phone is paired", 1, 0, 1, 1, ""},
        {"dock", "Dock: when it shows", "The apps you pinned and the ones that run, at the edge the bar is not on. Always keeps room for it beside the windows. On an empty workspace, it hides as soon as a window is there. Whenever it is hidden, the screen's edge brings it out", 2, 0, 3, 1, "", {"Never", "Always", "On an empty workspace", "Only at the screen's edge"}},
        {"dockPreviews", "Dock: window previews", "Pointing at a running app in the dock shows its windows, live. When off (and always on niri, which cannot share them) the popup has only their titles", 1, 0, 1, 1, ""},
        {"desktopIcons", "Desktop icons", "The files of your desktop folder on the wallpaper, and a menu on a right click there", 1, 0, 1, 1, ""},
        {"desktopIconSize", "Desktop icons: size", "How large the icons on the desktop are. Larger ones leave room for fewer; what does not fit where it was moves over until it does", 56, 32, 128, 8, " px"},
        {"overviewCardWidth", "Overview: window size", "Width of a window in the overview, as a percentage of the screen width", 22, 12, 40, 1, "%"},
    };
    if (file.empty()) {
        file_ = stateHome() + "/newshell/settings.json";
        if (fs::exists(file_)) {
            read(file_);
        } else {
            // bar-new's choices carry over, those of them that mean the same here.
            read(stateHome() + "/bar-new/settings.json");
        }
    } else {
        file_ = std::move(file);
        read(file_);
    }
}

const Settings::Def* Settings::find(const std::string& key) const {
    const auto found = std::ranges::find_if(defs_, [&](const Def& d) { return d.key == key; });
    return found == defs_.end() ? nullptr : &*found;
}

double Settings::value(const std::string& key) const {
    if (const auto found = overrides_.find(key); found != overrides_.end()) return found->second;
    const Def* def = find(key);
    return def ? def->def : 0.0;
}

std::string Settings::show(const std::string& key) const {
    char text[64];
    std::snprintf(text, sizeof text, "%.2f", value(key));
    std::string out = text;
    if (out.find('.') != std::string::npos) {
        while (out.back() == '0') out.pop_back();
        if (out.back() == '.') out.pop_back();
    }
    return out;
}

bool Settings::set(const std::string& key, double wanted) {
    const Def* def = find(key);
    if (!def || !std::isfinite(wanted)) return false;
    // Three decimals are plenty, and keep 0.25 steps from drifting.
    const double v = std::round(std::clamp(wanted, def->min, def->max) * 1000.0) / 1000.0;
    if (v == value(key)) return false;
    if (v == def->def) overrides_.erase(key);
    else overrides_[key] = v;
    ++revision_;
    save();
    return true;
}

bool Settings::nudge(const std::string& key, int direction, int times) {
    const Def* def = find(key);
    return def && set(key, value(key) + direction * times * def->step);
}

std::pair<int, int> Settings::replaceAll(const std::map<std::string, double>& values) {
    std::map<std::string, double> kept;
    int ignored = 0;
    for (const auto& [key, wanted] : values) {
        const Def* def = find(key);
        if (!def || !std::isfinite(wanted)) {
            ++ignored;
            continue;
        }
        const double v = std::round(std::clamp(wanted, def->min, def->max) * 1000.0) / 1000.0;
        if (v != def->def) kept[key] = v;
    }
    overrides_ = std::move(kept);
    ++revision_;
    save();
    return {static_cast<int>(overrides_.size()), ignored};
}

void Settings::reload() {
    ++revision_;
    overrides_.clear();
    if (fs::exists(file_)) read(file_);
}

bool Settings::reset(const std::string& key) {
    if (!overrides_.erase(key)) return false;
    ++revision_;
    save();
    return true;
}

void Settings::read(const std::string& file) {
    std::ifstream in(file);
    if (!in) return;
    try {
        const Json json = Json::parse(in);
        if (!json.is_object()) return;
        for (const Def& def : defs_) {
            if (!json.contains(def.key) || !json.at(def.key).is_number()) continue;
            const double v = json.at(def.key).get<double>();
            if (!std::isfinite(v)) continue;
            const double kept = std::clamp(v, def.min, def.max);
            if (kept != def.def) overrides_[def.key] = kept;
        }
    } catch (const std::exception&) {
        // A damaged file starts over, as if there were none.
    }
}

void Settings::save() const {
    Json json = Json::object();
    for (const auto& [key, v] : overrides_) json[key] = v;
    std::error_code error;
    fs::create_directories(fs::path(file_).parent_path(), error);
    const std::string temporary = file_ + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return;
        out << json.dump(1) << '\n';
    }
    fs::rename(temporary, file_, error);
}
