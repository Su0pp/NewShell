#pragma once

#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "art.hpp"
#include "desktop.hpp"

// A path as a file:// address.
std::string fileUri(const std::string& path);

// One thing in the desktop folder.
struct DeskFile {
    std::string name;   // the file's
    std::string label;  // what stands under the icon
    std::string path;
    bool folder = false;
    bool picture = false;                 // its icon is a small copy of itself, still to be made
    std::optional<DesktopApp> app;        // a launcher that may be started
    bool untrusted = false;               // a launcher that may not (it is not marked as a program)
    std::vector<std::string> iconNames;   // from the icon theme, best first
    std::string type;                     // "image/png"
    long long stamp = 0;                  // changes with the file
    std::shared_ptr<const Image> icon, thumbnail;
    bool iconTried = false;

    // Where it lies now: a monitor's name and a cell of its grid. No monitor: not laid out yet.
    std::string monitor;
    int column = 0, row = 0;
};

// The desktop folder: what is in it, where each thing lies, and what can be done with it. The places are kept in
// ~/.local/state/newshell/desktop.json.
class DeskFolder {
public:
    DeskFolder();
    ~DeskFolder();
    DeskFolder(const DeskFolder&) = delete;
    DeskFolder& operator=(const DeskFolder&) = delete;

    const std::string& path() const { return path_; }
    std::vector<DeskFile>& files() { return files_; }
    void forgetIcons();  // they are looked for again
    DeskFile* find(const std::string& name);

    // inotify, for the event loop; and what to do when it is readable (true if anything changed).
    int fd() const { return watch_; }
    bool process();

    struct Grid {
        std::string monitor;
        int columns = 0, rows = 0;
        bool operator==(const Grid&) const = default;
    };
    // Gives everything its cell: the saved one where that is free and on a monitor that is there, else the first
    // free one of the first monitor. True if something moved.
    bool arrange(const std::vector<Grid>& grids);
    // Puts files at a cell; those that cannot be exactly there go to the nearest free one.
    struct Place {
        std::string name, monitor;
        int column = 0, row = 0;
    };
    void place(const std::vector<Place>& places);
    enum class Order { Name, Type };
    void sort(Order order);

    // The rest works on the files themselves; the folder's watch then reports what changed.
    // An error to show, or "".
    std::string rename(const std::string& name, const std::string& to);
    std::string trash(const std::vector<std::string>& names);
    // The new folder's name, or "" if there is none.
    std::string makeFolder();
    // Copies or moves files in here, or into a folder of the desktop. Where they should lie once they are there.
    void take(const std::vector<std::string>& paths, bool move, const std::string& into, const std::optional<Place>& at);
    // An app's launcher, under the name its entry has: whether it is here, and a copy of it that may be started.
    // An error to show, or "".
    bool hasLauncher(const DesktopApp& app) { return find(app.id + ".desktop") != nullptr; }
    std::string addLauncher(const DesktopApp& app);
    void trust(const std::string& name);  // marks a launcher as a program
    void open(const DeskFile& file) const;

private:
    struct Saved {
        std::string monitor;
        int column = 0, row = 0;
    };
    void locate();
    void attach();
    void reload();
    void read();
    void save() const;
    std::string freeName(const std::string& folder, const std::string& wanted) const;

    std::string path_, stateFile_;
    int watch_ = -1, folderWatch_ = -1, parentWatch_ = -1;
    std::vector<DeskFile> files_;
    std::map<std::string, Saved> saved_;
    std::vector<Grid> grids_;
};
