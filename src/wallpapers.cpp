#include "wallpapers.hpp"

#include "settings.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <spawn.h>
#include <sys/eventfd.h>
#include <sys/resource.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <chrono>
#include <set>
#include <system_error>

extern char** environ;

namespace {

namespace fs = std::filesystem;

constexpr int thumbWidth = 480;
constexpr int thumbHeight = 300;  // 16:10
constexpr std::size_t maxBytes = 96 * 1024 * 1024;
constexpr std::size_t cacheLimit = 48;

std::string home() {
    const char* value = std::getenv("HOME");
    return value ? value : "";
}

bool pictureName(const fs::path& path) {
    std::string extension = path.extension().string();
    std::ranges::transform(extension, extension.begin(),
                           [](unsigned char c) { return std::tolower(c); });
    return extension == ".png" || extension == ".jpg" || extension == ".jpeg" ||
           extension == ".webp" || extension == ".bmp" || extension == ".gif" ||
           extension == ".tif" || extension == ".tiff" || extension == ".avif" ||
           Animated::kindByName(path.string()) == Animated::Kind::Video;
}

std::string lower(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

// What the size-prepared signal learned: the picture's own size.
struct Sizes {
    int width = 0, height = 0;
};

void onSizeKnown(GdkPixbufLoader* loader, int width, int height, gpointer user) {
    auto& sizes = *static_cast<Sizes*>(user);
    sizes.width = width;
    sizes.height = height;
    if (width <= 0 || height <= 0 || static_cast<long long>(width) * height > 400'000'000LL) {
        gdk_pixbuf_loader_set_size(loader, 0, 0);  // refuse
        return;
    }
    // Scaled so that it covers the thumbnail; the middle is cut out afterwards.
    const double scale = std::max(static_cast<double>(thumbWidth) / width,
                                  static_cast<double>(thumbHeight) / height);
    if (scale < 1.0) {
        gdk_pixbuf_loader_set_size(loader, std::max(thumbWidth, static_cast<int>(width * scale + 0.99)),
                                   std::max(thumbHeight, static_cast<int>(height * scale + 0.99)));
    }
}

bool readAll(const std::string& path, std::vector<unsigned char>& bytes) {
    std::error_code error;
    const auto length = fs::file_size(path, error);
    if (error || length == 0 || length > maxBytes) return false;
    bytes.resize(length);
    std::ifstream file(path, std::ios::binary);
    return static_cast<bool>(file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(length)));
}

// Where a picture's thumbnail is kept between runs: named by the file's place, size and time, so
// a changed picture gets a new one.
std::string cacheFile(const std::string& path) {
    std::error_code error;
    const auto size = fs::file_size(path, error);
    const auto time = fs::last_write_time(path, error).time_since_epoch().count();
    const std::string key = path + '\0' + std::to_string(size) + '\0' + std::to_string(time);
    gchar* sum = g_compute_checksum_for_string(G_CHECKSUM_SHA1, key.c_str(), static_cast<gssize>(key.size()));
    const std::string name = sum ? sum : "";
    g_free(sum);
    const char* base = std::getenv("XDG_CACHE_HOME");
    const std::string folder = (base && *base ? std::string(base) : home() + "/.cache") + "/newshell/wallpaper-thumbs";
    return name.empty() ? "" : folder + "/" + name + ".png";
}

// `thumb` is set to the cut that was made, for keeping.
bool decodeBytes(const std::vector<unsigned char>& bytes, std::shared_ptr<const Image>& out, Sizes& sizes,
                 GdkPixbuf** cut = nullptr) {
    GdkPixbufLoader* loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(onSizeKnown), &sizes);
    const bool written = gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr);
    const bool closed = gdk_pixbuf_loader_close(loader, nullptr);
    GdkPixbuf* pixbuf = written && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;
    bool ok = false;
    if (pixbuf && gdk_pixbuf_get_bits_per_sample(pixbuf) == 8) {
        const int width = gdk_pixbuf_get_width(pixbuf);
        const int height = gdk_pixbuf_get_height(pixbuf);
        const int channels = gdk_pixbuf_get_n_channels(pixbuf);
        const int stride = gdk_pixbuf_get_rowstride(pixbuf);
        const guchar* source = gdk_pixbuf_read_pixels(pixbuf);
        if (width > 0 && height > 0 && (channels == 3 || channels == 4)) {
            // The largest 16:10 area in the middle.
            int cutWidth = width, cutHeight = width * thumbHeight / thumbWidth;
            if (cutHeight > height) {
                cutHeight = height;
                cutWidth = height * thumbWidth / thumbHeight;
            }
            cutWidth = std::max(1, cutWidth);
            cutHeight = std::max(1, cutHeight);
            if (cut) {
                // A reference to the part that is shown, for the cache.
                *cut = gdk_pixbuf_new_subpixbuf(pixbuf, (width - cutWidth) / 2, (height - cutHeight) / 2, cutWidth, cutHeight);
            }
            auto image = std::make_shared<Image>();
            image->id = newImageId();
            image->size = cutWidth;
            image->height = cutHeight;
            image->pixels.resize(static_cast<std::size_t>(cutWidth) * cutHeight * 4);
            unsigned char* result = image->pixels.data();
            for (int y = 0; y < cutHeight; ++y) {
                const guchar* in = source + static_cast<std::size_t>((height - cutHeight) / 2 + y) * stride +
                                   static_cast<std::size_t>((width - cutWidth) / 2) * channels;
                for (int x = 0; x < cutWidth; ++x, in += channels, result += 4) {
                    const int alpha = channels == 4 ? in[3] : 255;
                    for (int c = 0; c < 3; ++c)
                        result[c] = static_cast<unsigned char>((in[c] * alpha + 127) / 255);
                    result[3] = static_cast<unsigned char>(alpha);
                }
            }
            out = std::move(image);
            ok = true;
        }
    }
    g_object_unref(loader);
    return ok;
}

// The thumbnail of a picture: from the cache when it is there, else made from the picture
// itself (which is what takes the time) and kept for next time.
// A video has no picture of its own: its poster stands for it.
std::string sourceOf(const std::string& path) {
    if (Animated::kindByName(path) != Animated::Kind::Video) return path;
    return Animated::makePoster(path, Animated::Kind::Video);
}

bool decode(const std::string& path, std::shared_ptr<const Image>& out, Sizes& sizes) {
    const std::string cached = cacheFile(path);
    std::vector<unsigned char> bytes;
    const bool video = Animated::kindByName(path) == Animated::Kind::Video;
    if (!cached.empty() && readAll(cached, bytes)) {
        Sizes ignored;
        if (decodeBytes(bytes, out, ignored)) {
            // The picture's own size comes from its header, which is quick to read.
            int width = 0, height = 0;
            const std::string poster = video ? Animated::posterFile(path) : path;
            if (video && !fs::exists(poster)) {
                sizes = {};  // not known without the poster
            } else if (gdk_pixbuf_get_file_info(poster.c_str(), &width, &height)) {
                sizes.width = width;
                sizes.height = height;
            } else {
                sizes = ignored;
            }
            return true;
        }
    }
    const std::string source = sourceOf(path);
    if (source.empty() || !readAll(source, bytes)) return false;
    GdkPixbuf* cut = nullptr;
    if (!decodeBytes(bytes, out, sizes, &cut)) return false;
    if (cut && !cached.empty()) {
        std::error_code error;
        fs::create_directories(fs::path(cached).parent_path(), error);
        // Written under another name and moved into place, so a half-written file is never read.
        const std::string temporary = cached + "." + std::to_string(getpid()) + "." +
                                      std::to_string(reinterpret_cast<std::uintptr_t>(cut)) + ".tmp";
        if (gdk_pixbuf_save(cut, temporary.c_str(), "png", nullptr, "compression", "1", nullptr)) {
            fs::rename(temporary, cached, error);
            if (error) fs::remove(temporary, error);
        }
    }
    if (cut) g_object_unref(cut);
    return true;
}

bool isCached(const std::string& path) {
    std::error_code error;
    const std::string cached = cacheFile(path);
    return !cached.empty() && fs::exists(cached, error);
}

// Runs a shell script without waiting for what it starts: the outer shell puts the
// work in the background and leaves at once.
void runDetached(const std::string& script, const std::vector<std::string>& arguments) {
    std::vector<std::string> storage = {"sh", "-c", "( " + script + " ) </dev/null >/dev/null 2>&1 &",
                                        "sh"};
    storage.insert(storage.end(), arguments.begin(), arguments.end());
    std::vector<char*> argv;
    for (std::string& part : storage) argv.push_back(part.data());
    argv.push_back(nullptr);
    pid_t pid = 0;
    if (posix_spawnp(&pid, "sh", nullptr, nullptr, argv.data(), environ) == 0) {
        int status = 0;
        while (waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    }
}

// Puts a still picture on outputs through hyprpaper. Newer hyprpaper takes the path directly; older ones
// must preload it first. An empty list is "everything" (not understood by every version, so callers
// give names when they know them).
void showStill(const std::string& path, const std::vector<std::string>& outputs) {
    const char* script =
        "img=\"$1\"; shift; "
        "set_one() { out=$(hyprctl hyprpaper wallpaper \"$1,$img\" 2>&1); "
        "case \"$out\" in ok*|\"\") ;; *) hyprctl hyprpaper preload \"$img\" >/dev/null 2>&1; "
        "hyprctl hyprpaper wallpaper \"$1,$img\" >/dev/null 2>&1 ;; esac; }; "
        "if [ $# -eq 0 ]; then set_one \"\"; else for m in \"$@\"; do set_one \"$m\"; done; fi";
    std::vector<std::string> arguments = {path};
    arguments.insert(arguments.end(), outputs.begin(), outputs.end());
    runDetached(script, arguments);
}

}  // namespace

Wallpapers::Wallpapers() {
    if (const char* folder = std::getenv("NEWSHELL_WALLPAPERS"); folder && *folder) {
        folder_ = folder;
    } else {
        folder_ = home() + "/Pictures/Wallpapers";
    }
    const char* state = std::getenv("XDG_STATE_HOME");
    stateFile_ = (state && *state ? std::string(state) : home() + "/.local/state") +
                 "/newshell/wallpapers";
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    if (event_ < 0) throw std::system_error(errno, std::generic_category(), "eventfd");
    seedFile_ = (fs::path(stateFile_).parent_path() / "themeseed").string();
    readState();
    loadSeeds();
    Animated::killStale();
    animated_ = std::make_unique<Animated>(
        [this] {
            const std::uint64_t one = 1;
            if (write(event_, &one, sizeof one) < 0) {}
        },
        [](const std::string& path, const std::vector<std::string>& outputs) { showStill(path, outputs); });
    const unsigned cores = std::max(1u, std::thread::hardware_concurrency());
    const unsigned count = std::clamp(cores > 1 ? cores - 1 : 1u, 1u, 3u);
    for (unsigned i = 0; i < count; ++i) threads_.emplace_back([this] { work(); });
    warmer_ = std::thread([this] { warm(); });
}

Wallpapers::~Wallpapers() {
    {
        const std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    wake_.notify_all();
    warmWake_.notify_all();
    seedWake_.notify_all();
    if (seeder_.joinable()) seeder_.join();
    for (std::thread& thread : threads_) thread.join();
    warmer_.join();
    animated_.reset();  // stops the players, and its worker was using event_
    close(event_);
}

void Wallpapers::reload() {
    {
        // A look at the folder again also means: make the thumbnails of anything new.
        const std::lock_guard lock(mutex_);
        warmAgain_ = true;
    }
    warmWake_.notify_all();
    files_.clear();
    std::error_code error;
    for (fs::directory_iterator it(folder_, fs::directory_options::skip_permission_denied, error), end;
         !error && it != end; it.increment(error)) {
        std::error_code entryError;
        if (!it->is_regular_file(entryError) || !pictureName(it->path())) continue;
        Wallpaper wallpaper;
        wallpaper.path = it->path().string();
        wallpaper.name = it->path().stem().string();
        wallpaper.bytes = it->file_size(entryError);
        files_.push_back(std::move(wallpaper));
    }
    std::ranges::sort(files_, [](const Wallpaper& a, const Wallpaper& b) {
        const std::string x = lower(a.name), y = lower(b.name);
        return x != y ? x < y : a.name < b.name;
    });
    // Sizes learned earlier belong to the same files.
    for (Wallpaper& wallpaper : files_) {
        if (const auto found = sizes_.find(wallpaper.path); found != sizes_.end()) {
            wallpaper.width = found->second.first;
            wallpaper.height = found->second.second;
        }
    }
}

std::shared_ptr<const Image> Wallpapers::thumbnail(std::size_t index) {
    if (index >= files_.size()) return nullptr;
    const std::string& path = files_[index].path;
    Entry& entry = thumbnails_[path];
    entry.lastUse = ++useCounter_;
    if (entry.image) return entry.image;
    {
        const std::lock_guard lock(mutex_);
        // The newest request goes first: it is what is on screen now.
        if (entry.queued) {
            std::erase(wanted_, path);
        }
        wanted_.push_front(path);
        entry.queued = true;
    }
    wake_.notify_one();
    return nullptr;
}

void Wallpapers::trimThumbnails(std::size_t keep) {
    while (thumbnails_.size() > keep) {
        const auto oldest = std::ranges::min_element(thumbnails_, {}, [](const auto& e) {
            return e.second.queued ? ~std::uint64_t{0} : e.second.lastUse;
        });
        if (oldest->second.queued) break;
        thumbnails_.erase(oldest);
    }
}

bool Wallpapers::collect() {
    std::uint64_t counter = 0;
    if (read(event_, &counter, sizeof counter) < 0) return false;
    std::deque<Done> done;
    std::optional<SeedDone> found;
    {
        const std::lock_guard lock(mutex_);
        done.swap(finished_);
        found.swap(seedDone_);
    }
    // A seed for the picture the theme follows now; one for a picture left since is only remembered.
    if (found) {
        seeds_[found->path] = {found->modified, found->seed};
        saveSeeds();
        if (found->path == themePath_) seedReady_ = found->seed;
    }
    bool any = false;
    for (Done& item : done) {
        Entry& entry = thumbnails_[item.path];
        entry.queued = false;
        entry.image = std::move(item.image);
        entry.lastUse = ++useCounter_;
        if (item.width > 0) sizes_[item.path] = {item.width, item.height};
        for (Wallpaper& wallpaper : files_) {
            if (wallpaper.path == item.path) {
                wallpaper.width = item.width;
                wallpaper.height = item.height;
            }
        }
        any = true;
    }
    // Keep the memory bounded: the least recently shown go.
    while (thumbnails_.size() > cacheLimit) {
        const auto oldest = std::ranges::min_element(thumbnails_, {}, [](const auto& e) {
            return e.second.queued ? ~std::uint64_t{0} : e.second.lastUse;
        });
        if (oldest->second.queued) break;
        thumbnails_.erase(oldest);
    }
    return any;
}

void Wallpapers::work() {
    while (true) {
        std::string path;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [this] { return stopping_ || !wanted_.empty(); });
            if (stopping_) return;
            path = std::move(wanted_.front());
            wanted_.pop_front();
        }
        Done done;
        done.path = path;
        Sizes sizes;
        std::shared_ptr<const Image> image;
        if (decode(path, image, sizes)) {
            done.image = std::move(image);
            done.width = sizes.width;
            done.height = sizes.height;
        }
        {
            const std::lock_guard lock(mutex_);
            finished_.push_back(std::move(done));
        }
        const std::uint64_t one = 1;
        if (write(event_, &one, sizeof one) < 0) {}
    }
}

// Makes the thumbnails of the whole folder in the background, gently, so that opening the picker
// finds them ready: at start, and whenever the folder is looked at again. What no picture of the
// folder needs any more is removed from the cache.
void Wallpapers::warm() {
    // Behind everything else the shell does.
    setpriority(PRIO_PROCESS, static_cast<id_t>(syscall(SYS_gettid)), 15);
    bool first = true;
    while (true) {
        {
            std::unique_lock lock(mutex_);
            if (!first) warmWake_.wait(lock, [this] { return stopping_ || warmAgain_; });
            if (stopping_) return;
            warmAgain_ = false;
        }
        first = false;
        std::vector<std::string> pictures;
        std::error_code error;
        for (fs::directory_iterator it(folder_, fs::directory_options::skip_permission_denied, error), end;
             !error && it != end; it.increment(error)) {
            std::error_code entryError;
            if (it->is_regular_file(entryError) && pictureName(it->path())) pictures.push_back(it->path().string());
        }
        if (error) continue;
        std::set<std::string> keep;
        for (const std::string& path : pictures) {
            {
                const std::lock_guard lock(mutex_);
                if (stopping_) return;
            }
            const std::string cached = cacheFile(path);
            if (cached.empty()) continue;
            keep.insert(cached);
            if (isCached(path)) continue;
            std::shared_ptr<const Image> image;
            Sizes sizes;
            decode(path, image, sizes);
        }
        // Posters of videos and GIFs that are gone or changed (what is chosen is kept, wherever it is from).
        {
            std::set<std::string> posters;
            for (const std::string& path : pictures) {
                if (Animated::kindByName(path) != Animated::Kind::None) posters.insert(Animated::posterFile(path));
            }
            {
                const std::lock_guard lock(mutex_);
                for (const std::string& file : chosen_) {
                    if (Animated::kindByName(file) != Animated::Kind::None) posters.insert(Animated::posterFile(file));
                }
            }
            if (!pictures.empty()) {
                const std::string posterFolder = fs::path(Animated::posterFile(pictures.front())).parent_path().string();
                for (fs::directory_iterator it(posterFolder, error), end; !error && it != end; it.increment(error)) {
                    if (it->path().extension() == ".png" && !posters.contains(it->path().string())) {
                        std::error_code removeError;
                        fs::remove(it->path(), removeError);
                    }
                }
            }
        }
        // Thumbnails of pictures that are gone or changed.
        if (!pictures.empty()) {
            const std::string folder = fs::path(cacheFile(pictures.front())).parent_path().string();
            for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error)) {
                if (it->path().extension() == ".png" && !keep.contains(it->path().string())) {
                    std::error_code removeError;
                    fs::remove(it->path(), removeError);
                }
            }
        }
    }
}

// ---- Putting a picture on the screen -----------------------------------------

void Wallpapers::apply(const std::string& path, const std::string& monitor, bool follow) {
    std::vector<std::string> outputs;
    if (monitor.empty()) outputs = monitors_;
    else outputs.push_back(monitor);
    Animated::Kind kind = Animated::kindByName(path);
    if (kind == Animated::Kind::Gif) {
        // A GIF goes to hyprpaper itself when it can play them (and the setting does not say awww).
        const int choice = static_cast<int>(Settings::get().value("wallpaperGif"));
        if (!Animated::stillsBySwaybg() && (choice == 1 || (choice == 0 && Animated::hyprpaperPlaysGifs())))
            kind = Animated::Kind::None;
    }
    if (kind == Animated::Kind::None) {
        // "All monitors" is every monitor by name: an empty monitor in hyprpaper's command is not
        // understood by every version.
        // On niri the worker starts swaybg (in stillShown); on Hyprland hyprpaper is asked here.
        if (!Animated::stillsBySwaybg()) showStill(path, outputs);
        animated_->stillShown(path, outputs);
    }
    if (monitor.empty()) {
        active_.clear();
        for (const std::string& name : monitors_) active_[name] = path;
    }
    active_[monitor.empty() ? "*" : monitor] = path;
    remember(path, monitor);
    if (kind != Animated::Kind::None) {
        // The player puts its poster picture under itself first, then starts. Every other monitor is
        // given the picture it shows, because awww covers all of them while a GIF runs.
        posters_[Animated::posterFile(path)] = path;
        std::map<std::string, std::string> stills;
        for (const std::string& name : monitors_) {
            const auto own = saved_.find(name);
            const auto all = saved_.find("");
            const std::string shown = own != saved_.end() ? own->second : all != saved_.end() ? all->second : std::string();
            if (shown.empty()) continue;
            const Animated::Kind shownKind = Animated::kindByName(shown);
            const std::string poster = shownKind == Animated::Kind::None ? std::string() : Animated::posterFile(shown);
            std::error_code error;
            if (!poster.empty() && fs::exists(poster, error)) stills[name] = poster;
            else if (shownKind == Animated::Kind::None || shownKind == Animated::Kind::Webp) stills[name] = shown;
        }
        static const char* const decoders[] = {"auto-safe", "nvdec", "no"};
        const std::size_t choice = std::min<std::size_t>(2, static_cast<std::size_t>(std::max(0.0, Settings::get().value("wallpaperDecode"))));
        animated_->play(kind, path, outputs, stills, monitors_, decoders[choice]);
    }
    if (follow) followTheme(path);
}

void Wallpapers::remember(const std::string& path, const std::string& monitor) {
    ++revision_;
    // Choosing for every monitor replaces everything; for one monitor, only its entry.
    if (monitor.empty()) saved_.clear();
    saved_[monitor] = path;
    std::ostringstream lines;
    for (const auto& [name, file] : saved_) lines << name << '|' << file << '\n';
    std::error_code error;
    fs::create_directories(fs::path(stateFile_).parent_path(), error);
    std::ofstream out(stateFile_, std::ios::trunc);
    out << lines.str();
    publishChosen();
}

// The warming thread must not delete the poster of a wallpaper that is in use.
void Wallpapers::publishChosen() {
    const std::lock_guard lock(mutex_);
    chosen_.clear();
    for (const auto& [name, file] : saved_) chosen_.push_back(file);
}

void Wallpapers::readState() {
    std::ifstream in(stateFile_);
    std::string line;
    while (std::getline(in, line)) {
        const std::size_t bar = line.find('|');
        if (bar == std::string::npos || bar + 1 >= line.size()) continue;
        saved_[line.substr(0, bar)] = line.substr(bar + 1);
    }
    publishChosen();
}

void Wallpapers::reloadState() {
    saved_.clear();
    readState();
    restore();
    // The pictures are new, so the theme follows one of them: the one for all monitors, else the first.
    const std::string path = preferredPath();
    if (!path.empty()) followTheme(path);
}

// ---- The wallpaper theme -----------------------------------------------------

std::string Wallpapers::preferredPath() const {
    std::error_code error;
    if (const auto all = saved_.find(""); all != saved_.end() && fs::exists(all->second, error)) return all->second;
    for (const auto& [monitor, path] : saved_) {
        if (fs::exists(path, error)) return path;
    }
    return {};
}

void Wallpapers::loadSeeds() {
    std::ifstream in(seedFile_);
    std::string line;
    while (std::getline(in, line)) {
        std::istringstream fields(line);
        std::string kind;
        std::getline(fields, kind, '\t');
        if (kind == "last") {
            std::getline(fields, themePath_);
        } else if (kind == "seed") {
            std::string modified, hue, chroma, chromatic, path;
            std::getline(fields, modified, '\t');
            std::getline(fields, hue, '\t');
            std::getline(fields, chroma, '\t');
            std::getline(fields, chromatic, '\t');
            std::getline(fields, path);
            if (path.empty() || seeds_.size() >= 64) continue;
            char* end = nullptr;
            KnownSeed known;
            known.modified = std::strtoll(modified.c_str(), &end, 10);
            known.seed.hue = std::strtof(hue.c_str(), nullptr);
            known.seed.chroma = std::strtof(chroma.c_str(), nullptr);
            known.seed.chromatic = chromatic == "1";
            if (!(known.seed.hue >= 0 && known.seed.hue < 360.5f) || !(known.seed.chroma >= 0 && known.seed.chroma < 1)) continue;
            seeds_[path] = known;
        }
    }
}

void Wallpapers::saveSeeds() const {
    std::error_code error;
    fs::create_directories(fs::path(seedFile_).parent_path(), error);
    std::ostringstream text;
    if (!themePath_.empty()) text << "last\t" << themePath_ << '\n';
    for (const auto& [path, known] : seeds_) {
        text << "seed\t" << known.modified << '\t' << known.seed.hue << '\t' << known.seed.chroma << '\t'
             << (known.seed.chromatic ? 1 : 0) << '\t' << path << '\n';
    }
    std::ofstream out(seedFile_, std::ios::trunc);
    if (out) out << text.str();
}

void Wallpapers::startFollowing() {
    // What the theme followed last time, or on a first run what is on the screen now.
    std::string path = themePath_;
    std::error_code error;
    if (path.empty() || !fs::exists(path, error)) path = preferredPath();
    if (!path.empty()) followTheme(path);
}

void Wallpapers::followTheme(const std::string& path) {
    std::error_code error;
    const auto written = fs::last_write_time(path, error);
    if (error) return;
    const std::int64_t modified = std::chrono::duration_cast<std::chrono::seconds>(
                                      std::chrono::clock_cast<std::chrono::system_clock>(written).time_since_epoch())
                                      .count();
    const bool changed = themePath_ != path;
    themePath_ = path;
    if (const auto known = seeds_.find(path); known != seeds_.end() && known->second.modified == modified) {
        seedReady_ = known->second.seed;
        if (changed) saveSeeds();
        const std::uint64_t one = 1;
        if (write(event_, &one, sizeof one) < 0) {}  // wakes the loop
        return;
    }
    if (changed) saveSeeds();
    {
        const std::lock_guard lock(mutex_);
        seedWanted_ = path;
    }
    if (!seeder_.joinable()) seeder_ = std::thread([this] { seedLoop(); });
    seedWake_.notify_all();
}

bool Wallpapers::takeSeed(palette::Seed& seed) {
    if (!seedReady_) return false;
    seed = *seedReady_;
    seedReady_.reset();
    return true;
}

void Wallpapers::seedLoop() {
    std::unique_lock lock(mutex_);
    while (!stopping_) {
        seedWake_.wait(lock, [&] { return stopping_ || !seedWanted_.empty(); });
        if (stopping_) break;
        const std::string path = std::move(seedWanted_);
        seedWanted_.clear();
        lock.unlock();
        std::error_code error;
        const auto written = fs::last_write_time(path, error);
        const std::int64_t modified = error ? 0 : std::chrono::duration_cast<std::chrono::seconds>(
                                                       std::chrono::clock_cast<std::chrono::system_clock>(written).time_since_epoch())
                                                       .count();
        const std::string source = sourceOf(path);
        const std::optional<palette::Seed> seed = source.empty() ? std::nullopt : palette::seedFromFile(source);
        lock.lock();
        // A picture that cannot be read is no news: the colours stay as they are.
        if (seed) seedDone_ = SeedDone{path, modified, *seed};
        lock.unlock();
        const std::uint64_t one = 1;
        if (write(event_, &one, sizeof one) < 0) {}
        lock.lock();
    }
}

void Wallpapers::restore() {
    // apply() rewrites the state file, so work from a copy. The "all" entry comes first, so a
    // monitor's own choice lands after it.
    const std::map<std::string, std::string> wanted = saved_;
    std::error_code error;
    if (const auto all = wanted.find(""); all != wanted.end() && fs::exists(all->second, error))
        apply(all->second, "", false);
    for (const auto& [monitor, path] : wanted) {
        if (monitor.empty() || !fs::exists(path, error)) continue;
        apply(path, monitor, false);
    }
}

void Wallpapers::askHyprpaper() {
    FILE* pipe = popen("hyprctl hyprpaper listactive 2>/dev/null", "r");
    if (!pipe) return;
    char buffer[4096];
    std::string text;
    while (std::size_t got = std::fread(buffer, 1, sizeof buffer, pipe)) text.append(buffer, got);
    pclose(pipe);
    std::istringstream lines(text);
    std::string line;
    std::map<std::string, std::string> found;
    while (std::getline(lines, line)) {
        // "DP-1 = /path/to/image.png"
        const std::size_t equals = line.find(" = ");
        if (equals == std::string::npos) continue;
        const std::string monitor = line.substr(0, equals);
        std::string path = line.substr(equals + 3);
        while (!path.empty() && std::isspace(static_cast<unsigned char>(path.back()))) path.pop_back();
        if (const auto poster = posters_.find(path); poster != posters_.end()) path = poster->second;
        if (!monitor.empty() && !path.empty() && path.front() == '/') found[monitor] = path;
    }
    if (!found.empty()) active_ = std::move(found);
}

std::string Wallpapers::current(const std::string& monitor) {
    askHyprpaper();
    if (const auto it = active_.find(monitor); it != active_.end()) return it->second;
    if (const auto it = saved_.find(monitor); it != saved_.end()) return it->second;
    if (const auto it = active_.find("*"); it != active_.end()) return it->second;
    if (const auto it = saved_.find(""); it != saved_.end()) return it->second;
    return {};
}
