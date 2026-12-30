#include "deskfiles.hpp"

#include <fcntl.h>
#include <gio/gio.h>
#include <sys/inotify.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <climits>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <tuple>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

constexpr std::size_t maxFiles = 2000;

std::string environment(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

// Folders first, then by name as people sort it: capitals do not matter, 2 comes before 10.
bool nameBefore(const DeskFile& a, const DeskFile& b) {
    if (a.folder != b.folder) return a.folder;
    const std::string left = lowered(a.label), right = lowered(b.label);
    const int order = strverscmp(left.c_str(), right.c_str());
    return order != 0 ? order < 0 : a.name < b.name;
}

std::string text(GError* error) {
    std::string out = error ? error->message : "It did not work";
    if (error) g_error_free(error);
    return out;
}

bool plain(const std::string& name) {
    return !name.empty() && name != "." && name != ".." && name.size() <= 255 && name.find('/') == std::string::npos;
}

// What a package of Nix brought, wherever the links to it lead from. Nobody but root can put something there.
bool inNixStore(const std::string& path) {
    std::error_code error;
    const std::string real = fs::canonical(path, error).string();
    return !error && real.starts_with("/nix/store/");
}

}  // namespace

std::string fileUri(const std::string& path) {
    gchar* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    std::string out = uri ? uri : "";
    g_free(uri);
    return out;
}

DeskFolder::DeskFolder() {
    const std::string state = environment("XDG_STATE_HOME");
    stateFile_ = (state.empty() ? environment("HOME") + "/.local/state" : state) + "/newshell/desktop.json";
    locate();
    read();
    attach();
    reload();
}

DeskFolder::~DeskFolder() {
    if (watch_ >= 0) close(watch_);
}

// XDG_DESKTOP_DIR of ~/.config/user-dirs.dirs, or ~/Desktop.
void DeskFolder::locate() {
    const std::string home = environment("HOME");
    path_ = home + "/Desktop";
    std::string wanted = environment("XDG_DESKTOP_DIR");
    if (wanted.empty()) {
        const std::string config = environment("XDG_CONFIG_HOME");
        std::ifstream in((config.empty() ? home + "/.config" : config) + "/user-dirs.dirs");
        for (std::string line; std::getline(in, line);) {
            const std::size_t at = line.find("XDG_DESKTOP_DIR=\"");
            if (at == std::string::npos || line.find('#') < at) continue;
            const std::size_t start = at + 17, end = line.find('"', start);
            if (end != std::string::npos) wanted = line.substr(start, end - start);
        }
    }
    if (wanted.starts_with("$HOME")) wanted = home + wanted.substr(5);
    while (wanted.size() > 1 && wanted.back() == '/') wanted.pop_back();
    // The home folder itself means "no desktop folder": ~/Desktop is used if it is there.
    if (wanted.starts_with('/') && wanted != home) path_ = wanted;
}

void DeskFolder::attach() {
    if (watch_ < 0) watch_ = inotify_init1(IN_CLOEXEC | IN_NONBLOCK);
    if (watch_ < 0) return;
    if (folderWatch_ < 0)
        folderWatch_ = inotify_add_watch(watch_, path_.c_str(),
                                         IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE | IN_ATTRIB |
                                             IN_DELETE_SELF | IN_MOVE_SELF | IN_ONLYDIR);
    // While it does not exist its parent tells when it does.
    if (folderWatch_ < 0 && parentWatch_ < 0) {
        parentWatch_ = inotify_add_watch(watch_, fs::path(path_).parent_path().c_str(), IN_CREATE | IN_MOVED_TO | IN_ONLYDIR);
    } else if (folderWatch_ >= 0 && parentWatch_ >= 0) {
        inotify_rm_watch(watch_, parentWatch_);
        parentWatch_ = -1;
    }
}

bool DeskFolder::process() {
    bool any = false;
    alignas(inotify_event) char buffer[8192];
    for (;;) {
        const ssize_t size = ::read(watch_, buffer, sizeof buffer);
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) break;
        for (ssize_t at = 0; at < size;) {
            const auto* event = reinterpret_cast<const inotify_event*>(buffer + at);
            at += static_cast<ssize_t>(sizeof(inotify_event) + event->len);
            if (event->mask & IN_Q_OVERFLOW) any = true;
            if (event->wd == parentWatch_ && !(event->mask & IN_IGNORED)) {
                any |= event->len > 0 && fs::path(path_).filename() == event->name;
            } else if (event->wd == folderWatch_) {
                if (event->mask & (IN_DELETE_SELF | IN_MOVE_SELF | IN_IGNORED)) {
                    if (!(event->mask & IN_IGNORED)) inotify_rm_watch(watch_, folderWatch_);
                    folderWatch_ = -1;
                }
                any = true;
            }
        }
    }
    if (!any) return false;
    attach();
    reload();
    return true;
}

void DeskFolder::forgetIcons() {
    for (DeskFile& file : files_) {
        file.iconTried = false;
        if (file.thumbnail) file.picture = true;  // shown until the new one is there
    }
}

DeskFile* DeskFolder::find(const std::string& name) {
    const auto found = std::ranges::find(files_, name, &DeskFile::name);
    return found == files_.end() ? nullptr : &*found;
}

void DeskFolder::reload() {
    std::map<std::string, DeskFile> before;
    for (DeskFile& file : files_) before.emplace(file.name, std::move(file));
    files_.clear();
    std::error_code error;
    for (fs::directory_iterator walk(path_, error); !error && walk != fs::directory_iterator(); walk.increment(error)) {
        if (files_.size() >= maxFiles) break;
        DeskFile file;
        file.name = walk->path().filename().string();
        if (file.name.starts_with('.') || file.name.ends_with('~')) continue;
        file.path = path_ + "/" + file.name;
        struct stat info{};
        // A link that leads nowhere is still there.
        if (stat(file.path.c_str(), &info) != 0 && lstat(file.path.c_str(), &info) != 0) continue;
        file.stamp = static_cast<long long>(info.st_mtim.tv_sec) * 1000003 + info.st_mtim.tv_nsec / 1000 + info.st_mode + info.st_size * 31;
        const auto known = before.find(file.name);
        if (known != before.end() && known->second.stamp == file.stamp) {
            files_.push_back(std::move(known->second));
            continue;
        }
        file.folder = S_ISDIR(info.st_mode);
        file.label = file.name;
        if (known != before.end()) {
            file.monitor = known->second.monitor;
            file.column = known->second.column;
            file.row = known->second.row;
            file.thumbnail = known->second.thumbnail;  // until the new one is there
        }
        GFile* handle = g_file_new_for_path(file.path.c_str());
        if (GFileInfo* about = g_file_query_info(handle, "standard::icon,standard::content-type", G_FILE_QUERY_INFO_NONE, nullptr, nullptr)) {
            if (const char* type = g_file_info_get_content_type(about)) file.type = type;
            GIcon* icon = g_file_info_get_icon(about);
            if (icon && G_IS_THEMED_ICON(icon)) {
                for (const gchar* const* name = g_themed_icon_get_names(G_THEMED_ICON(icon)); name && *name; ++name)
                    if (!std::string_view(*name).ends_with("-symbolic")) file.iconNames.emplace_back(*name);
            }
            g_object_unref(about);
        }
        g_object_unref(handle);
        file.iconNames.emplace_back(file.folder ? "folder" : "text-x-generic");
        file.picture = file.type.starts_with("image/") && info.st_size < 40 * 1024 * 1024;
        if (!file.folder && file.name.ends_with(".desktop")) {
            if (std::optional<DesktopApp> app = readApplication(file.path)) {
                // Anything downloaded can look like a letter and be a program: only what is marked as one gets its
                // own name and icon, and starts.
                if (access(file.path.c_str(), X_OK) == 0 || inNixStore(file.path)) {
                    file.label = app->name;
                    file.iconNames.insert(file.iconNames.begin(), app->icon);
                    file.app = std::move(app);
                } else {
                    file.untrusted = true;
                }
            }
        }
        files_.push_back(std::move(file));
    }
    std::ranges::sort(files_, nameBefore);
}

// ---- Where things lie -----------------------------------------------------------------

void DeskFolder::read() {
    std::ifstream in(stateFile_);
    if (!in) return;
    try {
        const Json json = Json::parse(in);
        for (const auto& [name, at] : json.at("places").items())
            if (at.is_object() && saved_.size() < 2 * maxFiles)
                saved_[name] = {at.value("monitor", std::string{}), at.value("column", 0), at.value("row", 0)};
    } catch (const std::exception&) {
        // A damaged file starts over.
    }
}

void DeskFolder::save() const {
    Json places = Json::object();
    for (const auto& [name, at] : saved_)
        places[name] = {{"monitor", at.monitor}, {"column", at.column}, {"row", at.row}};
    std::error_code error;
    fs::create_directories(fs::path(stateFile_).parent_path(), error);
    const std::string temporary = stateFile_ + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return;
        out << Json{{"places", places}}.dump(1, ' ', false, Json::error_handler_t::replace) << '\n';
    }
    fs::rename(temporary, stateFile_, error);
}

bool DeskFolder::arrange(const std::vector<Grid>& grids) {
    grids_ = grids;
    if (grids.empty()) return false;
    using Cell = std::tuple<std::string, int, int>;
    std::set<Cell> taken;
    std::vector<DeskFile*> homeless;
    bool moved = false, learned = false;
    const auto put = [&](DeskFile& file, const Cell& cell) {
        taken.insert(cell);
        const auto& [monitor, column, row] = cell;
        if (file.monitor == monitor && file.column == column && file.row == row) return;
        file.monitor = monitor;
        file.column = column;
        file.row = row;
        moved = true;
    };
    for (DeskFile& file : files_) {
        const auto at = saved_.find(file.name);
        const auto grid = at == saved_.end() ? grids.end() : std::ranges::find(grids, at->second.monitor, &Grid::monitor);
        if (grid == grids.end() || at->second.column < 0 || at->second.row < 0 || at->second.column >= grid->columns ||
            at->second.row >= grid->rows || taken.contains({grid->monitor, at->second.column, at->second.row})) {
            // Its cell went to something else meanwhile: it gets one of its own again.
            if (grid != grids.end() && taken.contains({grid->monitor, at->second.column, at->second.row})) saved_.erase(at);
            homeless.push_back(&file);
            continue;
        }
        put(file, {grid->monitor, at->second.column, at->second.row});
    }
    for (DeskFile* file : homeless) {
        std::optional<Cell> cell;
        for (const Grid& grid : grids)
            for (int column = 0; column < grid.columns && !cell; ++column)
                for (int row = 0; row < grid.rows && !cell; ++row)
                    if (!taken.contains({grid.monitor, column, row})) cell = Cell{grid.monitor, column, row};
        if (!cell) {
            // The desktop is full: the rest is not shown.
            moved |= !file->monitor.empty();
            file->monitor.clear();
            continue;
        }
        put(*file, *cell);
        // Something new keeps the cell it got. What only lost its monitor for now keeps the old one.
        if (!saved_.contains(file->name)) {
            saved_[file->name] = {file->monitor, file->column, file->row};
            learned = true;
        }
    }
    if (learned) save();
    return moved;
}

void DeskFolder::place(const std::vector<Place>& places) {
    std::set<std::string> moving;
    for (const Place& place : places) moving.insert(place.name);
    std::set<std::tuple<std::string, int, int>> taken;
    for (const DeskFile& file : files_)
        if (!moving.contains(file.name) && !file.monitor.empty()) taken.insert({file.monitor, file.column, file.row});
    for (const Place& place : places) {
        const auto grid = std::ranges::find(grids_, place.monitor, &Grid::monitor);
        if (grid == grids_.end()) continue;
        int best = INT_MAX;
        Saved at{place.monitor, 0, 0};
        for (int column = 0; column < grid->columns; ++column) {
            for (int row = 0; row < grid->rows; ++row) {
                const int dx = column - place.column, dy = row - place.row, far = dx * dx + dy * dy;
                if (far >= best || taken.contains({place.monitor, column, row})) continue;
                best = far;
                at.column = column;
                at.row = row;
            }
        }
        if (best == INT_MAX) continue;
        taken.insert({at.monitor, at.column, at.row});
        saved_[place.name] = at;
    }
    save();
    arrange(grids_);
}

void DeskFolder::sort(Order order) {
    std::ranges::sort(files_, [&](const DeskFile& a, const DeskFile& b) {
        if (order == Order::Type && a.folder == b.folder && a.type != b.type) return a.type < b.type;
        return nameBefore(a, b);
    });
    for (const DeskFile& file : files_) saved_.erase(file.name);
    arrange(grids_);
}

// ---- What can be done -----------------------------------------------------------------

std::string DeskFolder::freeName(const std::string& folder, const std::string& wanted) const {
    std::error_code error;
    const auto there = [&](const std::string& name) { return fs::exists(fs::symlink_status(folder + "/" + name, error)); };
    if (!there(wanted)) return wanted;
    const std::string stem = fs::path(wanted).stem().string(), extension = fs::path(wanted).extension().string();
    for (int n = 2; n < 1000; ++n) {
        const std::string name = stem + " " + std::to_string(n) + extension;
        if (!there(name)) return name;
    }
    return "";
}

std::string DeskFolder::rename(const std::string& name, const std::string& to) {
    if (to == name) return "";
    if (!plain(to)) return "That is not a name a file can have";
    std::error_code error;
    if (fs::exists(fs::symlink_status(path_ + "/" + to, error))) return "\"" + to + "\" is there already";
    // The place goes along.
    const auto at = saved_.find(name);
    const std::optional<Saved> kept = at == saved_.end() ? std::nullopt : std::optional(at->second);
    if (::rename((path_ + "/" + name).c_str(), (path_ + "/" + to).c_str()) != 0) return std::strerror(errno);
    if (kept) {
        saved_.erase(name);
        saved_[to] = *kept;
        save();
    }
    if (DeskFile* file = find(name)) {
        file->name = file->label = to;
        file->path = path_ + "/" + to;
        file->stamp = 0;  // read again when the folder's watch tells, which is soon
    }
    return "";
}

std::string DeskFolder::trash(const std::vector<std::string>& names) {
    std::string problem;
    for (const std::string& name : names) {
        if (!plain(name)) continue;
        GFile* file = g_file_new_for_path((path_ + "/" + name).c_str());
        GError* error = nullptr;
        if (g_file_trash(file, nullptr, &error)) saved_.erase(name);
        else problem = text(error);
        g_object_unref(file);
    }
    save();
    return problem;
}

std::string DeskFolder::makeFolder() {
    std::error_code error;
    fs::create_directories(path_, error);
    const std::string name = freeName(path_, "New folder");
    return !name.empty() && mkdir((path_ + "/" + name).c_str(), 0777) == 0 ? name : "";
}

void DeskFolder::take(const std::vector<std::string>& paths, bool move, const std::string& into, const std::optional<Place>& at) {
    std::error_code error;
    if (into.empty()) fs::create_directories(path_, error);
    const std::string folder = into.empty() ? path_ : path_ + "/" + into;
    std::vector<Place> places;
    for (const std::string& path : paths) {
        fs::path source = fs::path(path).lexically_normal();
        if (!source.has_filename()) source = source.parent_path();  // "folder/"
        const std::string from = source.string();
        if (!plain(source.filename().string())) continue;
        // Not into where it is already, nor into itself.
        if (move && source.parent_path() == folder) continue;
        if (folder == from || folder.starts_with(from + "/")) continue;
        const std::string name = freeName(folder, source.filename().string());
        if (name.empty()) continue;
        const std::string target = folder + "/" + name;
        // A big copy takes a while and is not this program's to wait for.
        if (!move) launchCommand({"cp", "-a", "-T", "--", from, target});
        else if (::rename(from.c_str(), target.c_str()) != 0) launchCommand({"mv", "-n", "-T", "--", from, target});
        if (into.empty() && at) places.push_back({name, at->monitor, at->column, at->row});
    }
    if (!places.empty()) place(places);
}

std::string DeskFolder::addLauncher(const DesktopApp& app) {
    std::ifstream in(app.file, std::ios::binary);
    const std::string entry{std::istreambuf_iterator<char>(in), {}};
    if (!in || entry.empty()) return "Its entry cannot be read";
    std::error_code error;
    fs::create_directories(path_, error);
    const std::string target = path_ + "/" + app.id + ".desktop";
    // On NixOS an entry names the version it came with, which is gone some time after an update. A link to where the
    // entry is stays right.
    if (inNixStore(app.file)) return symlink(app.file.c_str(), target.c_str()) == 0 ? "" : std::strerror(errno);
    const int out = ::open(target.c_str(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0755);
    if (out < 0) return std::strerror(errno);
    std::size_t done = 0;
    while (done < entry.size()) {
        const ssize_t n = write(out, entry.data() + done, entry.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        done += static_cast<std::size_t>(n);
    }
    const int problem = errno;
    ::close(out);
    if (done == entry.size()) return "";
    unlink(target.c_str());
    return std::strerror(problem);
}

void DeskFolder::trust(const std::string& name) {
    const DeskFile* file = find(name);
    struct stat info{};
    if (file && stat(file->path.c_str(), &info) == 0) chmod(file->path.c_str(), info.st_mode | S_IXUSR);
}

void DeskFolder::open(const DeskFile& file) const {
    if (file.app) launchApplication(*file.app);
    else if (!file.untrusted) launchCommand({"xdg-open", file.path}, path_);
}
