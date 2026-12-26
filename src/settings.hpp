#pragma once

#include <cstdlib>
#include <map>
#include <string>
#include <utility>
#include <vector>

// The numbers worth changing at run time, in one place. Each has a default and limits; what is
// changed (from the launcher's `:settings`, or by editing the file) is kept in
// $XDG_STATE_HOME/newshell/settings.json and wins over the default. A value equal to its default
// is not stored, so deleting the file, or a row's reset button, goes back to the defaults.
// Looks live in theme.hpp and what is fixed at build time in config.hpp.
class Settings {
public:
    struct Def {
        std::string key, label, desc;
        double def, min, max, step;
        std::string unit;
        // A setting that is one of a few named things (the numbers 0, 1, 2 ...): the names, in order.
        std::vector<std::string> choices = {};
    };

    // The one set for the whole shell. It is read from disk the first time it is asked for.
    static Settings& get();

    const std::vector<Def>& defs() const { return defs_; }
    const Def* find(const std::string& key) const;
    double value(const std::string& key) const;
    bool isChanged(const std::string& key) const { return overrides_.contains(key); }
    // The value as shown, without needless decimals ("0.25", "20000").
    std::string show(const std::string& key) const;
    // Keeps the value inside its limits, and saves. True if it changed anything.
    bool set(const std::string& key, double value);
    bool nudge(const std::string& key, int direction, int times = 1);
    bool reset(const std::string& key);
    // What is changed from the defaults (for a backup), and the whole set put back from one:
    // unknown keys are skipped, values are kept inside their limits, and anything not named goes
    // back to its default. Returns how many were kept and how many were not understood.
    const std::map<std::string, double>& overrides() const { return overrides_; }
    std::pair<int, int> replaceAll(const std::map<std::string, double>& values);
    // Reads the file again (after a restore from outside).
    void reload();
    // Counts every change (from the settings page, a restore or a reset), so that whoever depends on a
    // setting can tell that something may have changed without comparing them all.
    unsigned revision() const { return revision_; }

    // What everything else reads.
    double launcherScrollSpeed() const { return value("launcherScrollSpeed"); }
    int clipboardMaxEntries() const { return static_cast<int>(value("clipboardMaxEntries")); }
    int clipboardMaxImages() const { return static_cast<int>(value("clipboardMaxImages")); }
    int clipboardMaxLength() const { return static_cast<int>(value("clipboardMaxLength")); }
    int notificationSeconds() const { return static_cast<int>(value("notificationSeconds")); }
    int volumeStep() const { return static_cast<int>(value("volumeStep")); }
    bool showPassiveTrayItems() const { return value("showPassiveTrayItems") != 0; }
    bool phone() const { return value("phone") != 0; }
    bool fileSearch() const { return value("fileSearch") != 0; }
    bool privacyPill() const { return value("privacyPill") != 0; }
    bool lyricsInBar() const { return value("lyricsInBar") != 0; }
    bool lyricsInPlayers() const { return value("lyricsInPlayers") != 0; }
    bool lyricsRoman() const { return value("lyricsRoman") != 0; }
    bool lockLyrics() const { return value("lockLyrics") != 0; }
    bool nightAuto() const { return value("nightAuto") != 0; }
    double nightLatitude() const { return value("nightLatitude"); }
    double nightLongitude() const { return value("nightLongitude"); }
    int nightTemperature() const { return static_cast<int>(value("nightTemperature")); }
    // 0 Tokyo Night, 1 colours made from the wallpaper.
    bool themeFromWallpaper() const { return value("theme") != 0; }
    double themeColourfulness() const { return value("themeChroma") / 100.0; }
    bool weather() const { return value("weather") != 0; }
    bool fahrenheit() const { return value("weatherUnit") != 0; }
    bool brightnessTogether() const { return value("brightnessTogether") != 0; }
    int eventReminder() const { return static_cast<int>(value("eventReminder")); }
    bool driveMount() const { return value("driveMount") != 0; }
    int colorFormat() const { return static_cast<int>(value("colorFormat")); }
    bool emojiType() const { return value("emojiType") != 0; }
    int emojiSkinTone() const { return static_cast<int>(value("emojiSkinTone")); }
    bool gameModeNotifications() const { return value("gameModeNotifications") != 0; }
    bool gameModeAuto() const { return value("gameModeAuto") != 0; }
    bool wallpaperPauseBattery() const { return value("wallpaperPauseBattery") != 0; }
    // NEWSHELL_NO_HUB_SYSTEM switches the card off for tests that count on the older layout.
    bool hubSystem() const { return value("hubSystem") != 0 && !std::getenv("NEWSHELL_NO_HUB_SYSTEM"); }
    bool osdVolume() const { return value("osdVolume") != 0; }
    bool osdDevices() const { return value("osdDevices") != 0; }
    bool osdLockKeys() const { return value("osdLockKeys") != 0; }
    bool mediaArtBackground() const { return value("mediaArtBackground") != 0; }
    bool captureCopy() const { return value("captureCopy") != 0; }
    bool captureSave() const { return value("captureSave") != 0; }
    int captureDelay() const { return static_cast<int>(value("captureDelay")); }
    int captureRecorder() const { return static_cast<int>(value("captureRecorder")); }
    bool captureAudioDesktop() const { return value("captureAudioDesktop") != 0; }
    bool captureAudioMic() const { return value("captureAudioMic") != 0; }
    // 0 off, 1 always shown, 2 while the workspace is empty, 3 only at the screen's edge (see DockMode).
    int dock() const { return std::getenv("NEWSHELL_NO_DESKTOP") ? 0 : static_cast<int>(value("dock")); }
    bool dockPreviews() const { return value("dockPreviews") != 0; }
    int desktopIconSize() const { return static_cast<int>(value("desktopIconSize")); }  // pixels
    bool desktopIcons() const { return value("desktopIcons") != 0 && !std::getenv("NEWSHELL_NO_DESKTOP"); }
    bool songCard() const { return value("songCard") != 0; }
    bool overviewLive() const { return value("overviewLive") != 0; }
    bool overviewMonitorOnly() const { return value("overviewMonitorOnly") != 0; }
    bool overviewThumbnails() const { return value("overviewThumbnails") != 0; }
    int overviewCardWidth() const { return static_cast<int>(value("overviewCardWidth")); }

    // Where it is kept; a setting file of a different name is for tests.
    explicit Settings(std::string file = "");

private:
    void read(const std::string& file);
    void save() const;

    std::vector<Def> defs_;
    std::map<std::string, double> overrides_;
    std::string file_;
    unsigned revision_ = 0;
};
