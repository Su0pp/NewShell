#pragma once

#include <cstdint>
#include <string>
#include <vector>

// A backup of how the shell is set up, in one JSON file you can copy to another machine:
//   settings        what `:settings` changed from the defaults
//   launcher        favourite and hidden apps, and how much each app is used
//   notifications   the apps whose notifications are muted
//   wallpapers      the picture chosen for each monitor (by path)
// Left out on purpose: the clipboard history (it can hold passwords), the notification history,
// the calculator's answers, and do not disturb (a switch of the moment).
namespace backup {

struct Result {
    bool ok = false;
    std::string message;       // one line for a person
    int missingWallpapers = 0;  // pictures in the backup that are not on this machine
};

// $XDG_DATA_HOME/newshell/backups, where the launcher's `:backup` page saves and looks.
std::string folder();
// newshell-backup-2026-12-07-163012.json
std::string newName();

// Writes the backup to `path` (the folder is made if it is not there).
Result save(const std::string& path);
// Reads a backup and puts it in place: the files of the shell are replaced, and what the shell
// is running now is not touched (App::reloadState does that). The state before is saved first
// as newshell-before-restore.json in the backups folder.
Result load(const std::string& path);

struct Entry {
    std::string path, name;
    std::int64_t time = 0;  // seconds since the epoch
    std::uint64_t size = 0;
};
// The backups in the folder, newest first.
std::vector<Entry> list(std::size_t most = 20);

}  // namespace backup
