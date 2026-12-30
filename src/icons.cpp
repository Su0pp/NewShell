#include "icons.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <set>
#include <system_error>

#include "programname.hpp"

namespace {

namespace fs = std::filesystem;

int iconSize = 64;    // decoded size: 4x the size on screen
int lookupSize = 32;  // the theme size asked for: 2x scale

// The dock and the desktop want larger ones: these sizes hold while one of theirs is made.
struct Sized {
    explicit Sized(int size) : icon(iconSize), look(lookupSize) {
        iconSize = size;
        lookupSize = size / 2;
    }
    ~Sized() {
        iconSize = icon;
        lookupSize = look;
    }
    int icon, look;
};
constexpr int largestSent = 1024;
constexpr std::size_t maxBytes = 4 * 1024 * 1024;
constexpr const char* extensions[] = {".svg", ".png", ".xpm"};

std::string environment(const char* name, const std::string& fallback) {
    const char* value = std::getenv(name);
    return value && *value ? std::string(value) : fallback;
}

bool isFile(const std::string& path) {
    struct stat info{};
    return stat(path.c_str(), &info) == 0 && S_ISREG(info.st_mode);
}

// Only ordinary files of a sensible size: never a pipe or device that could
// block or never end.
std::vector<unsigned char> readFile(const std::string& path) {
    struct stat info{};
    if (stat(path.c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
        static_cast<std::size_t>(info.st_size) > maxBytes)
        return {};
    std::vector<unsigned char> bytes;
    if (std::FILE* file = std::fopen(path.c_str(), "rb")) {
        bytes.resize(static_cast<std::size_t>(info.st_size));
        bytes.resize(std::fread(bytes.data(), 1, bytes.size(), file));
        std::fclose(file);
    }
    return bytes;
}

// The icon theme the desktop's GTK settings name.
std::string gtkTheme() {
    const std::string home = environment("HOME", "");
    const std::string config = environment("XDG_CONFIG_HOME", home + "/.config");
    for (const char* version : {"gtk-3.0", "gtk-4.0"}) {
        GKeyFile* file = g_key_file_new();
        const std::string path = config + "/" + version + "/settings.ini";
        std::string name;
        if (isFile(path) &&
            g_key_file_load_from_file(file, path.c_str(), G_KEY_FILE_NONE, nullptr)) {
            if (gchar* value =
                    g_key_file_get_string(file, "Settings", "gtk-icon-theme-name", nullptr)) {
                name = value;
                g_free(value);
            }
        }
        g_key_file_free(file);
        // Quotes are not part of the name, though some tools write them.
        std::erase(name, '"');
        std::erase(name, '\'');
        if (!name.empty()) return name;
    }
    return "";
}

// A name that stays inside the folder it is looked for in.
bool plainName(const std::string& name) {
    return !name.empty() && name.size() <= 200 && name.find('/') == std::string::npos &&
           name != "." && name != "..";
}

void onSizeKnown(GdkPixbufLoader* loader, int width, int height, gpointer) {
    const int longer = std::max(width, height);
    if (width <= 0 || height <= 0 || static_cast<long long>(width) * height > 16'000'000) {
        gdk_pixbuf_loader_set_size(loader, 0, 0);  // refuse
        return;
    }
    // Drawings are rendered at the wanted size; pixel art is only shrunk.
    const GdkPixbufFormat* format = gdk_pixbuf_loader_get_format(loader);
    const bool drawing =
        format && gdk_pixbuf_format_is_scalable(const_cast<GdkPixbufFormat*>(format));
    double scale = static_cast<double>(iconSize) / longer;
    if (!drawing) scale = std::min(1.0, scale);
    gdk_pixbuf_loader_set_size(loader, std::max(1, static_cast<int>(width * scale + 0.5)),
                               std::max(1, static_cast<int>(height * scale + 0.5)));
}

// A transparent square picture.
std::shared_ptr<Image> blank(int size) {
    auto image = std::make_shared<Image>();
    image->id = newImageId();
    image->size = size;
    image->pixels.assign(static_cast<std::size_t>(size) * size * 4, 0);
    return image;
}

unsigned char scaled(int value, int alpha) {
    return static_cast<unsigned char>((value * alpha + 127) / 255);
}

// Draws one premultiplied pixel over another.
void blend(unsigned char* below, const unsigned char* above) {
    const int rest = 255 - above[3];
    for (int c = 0; c < 4; ++c)
        below[c] = static_cast<unsigned char>(std::min(255, above[c] + scaled(below[c], rest)));
}

// Averages blocks of pixels, which keeps a shrunk picture smooth.
std::shared_ptr<Image> shrunk(const Image& source, int size) {
    auto image = blank(size);
    for (int y = 0; y < size; ++y) {
        const int top = y * source.size / size;
        const int bottom = std::max(top + 1, (y + 1) * source.size / size);
        for (int x = 0; x < size; ++x) {
            const int left = x * source.size / size;
            const int right = std::max(left + 1, (x + 1) * source.size / size);
            unsigned sum[4] = {};
            for (int sy = top; sy < bottom; ++sy) {
                for (int sx = left; sx < right; ++sx) {
                    const unsigned char* in =
                        &source.pixels[(static_cast<std::size_t>(sy) * source.size + sx) * 4];
                    for (int c = 0; c < 4; ++c) sum[c] += in[c];
                }
            }
            const unsigned count = static_cast<unsigned>((bottom - top) * (right - left));
            unsigned char* out = &image->pixels[(static_cast<std::size_t>(y) * size + x) * 4];
            for (int c = 0; c < 4; ++c)
                out[c] = static_cast<unsigned char>((sum[c] + count / 2) / count);
        }
    }
    return image;
}

// Gives the grey parts of a symbolic icon the text colour; coloured parts, such
// as warning marks, keep theirs.
void recolour(Image& image, const theme::Color& color) {
    const int wanted[3] = {static_cast<int>(color.r * 255 + 0.5f),
                           static_cast<int>(color.g * 255 + 0.5f),
                           static_cast<int>(color.b * 255 + 0.5f)};
    for (std::size_t i = 0; i + 3 < image.pixels.size(); i += 4) {
        unsigned char* pixel = &image.pixels[i];
        const int alpha = pixel[3];
        if (alpha == 0) continue;
        const int high = std::max({pixel[0], pixel[1], pixel[2]});
        const int low = std::min({pixel[0], pixel[1], pixel[2]});
        if ((high - low) * 255 > 56 * alpha) continue;  // clearly coloured
        for (int c = 0; c < 3; ++c) pixel[c] = scaled(wanted[c], alpha);
    }
}

// How far a folder's name suggests its icons are from the wanted size.
int folderScore(const fs::path& path) {
    if (path.extension() == ".svg") return 0;
    for (const fs::path& part : path.parent_path()) {
        const std::string name = part.string();
        int width = 0;
        char rest = 0;
        if (std::sscanf(name.c_str(), "%dx%c", &width, &rest) == 2 ||
            (std::sscanf(name.c_str(), "%d%c", &width, &rest) == 1)) {
            if (width > 0 && width <= 1024)
                return 1 + 2 * std::abs(width - lookupSize) + (width < lookupSize ? 1 : 0);
        }
    }
    return 2;
}

// Looks through a program's own icon folder, which may or may not be laid out
// like a theme.
std::string findBelow(const std::string& folder, const std::string& name) {
    for (const char* extension : extensions) {
        const std::string path = folder + "/" + name + extension;
        if (isFile(path)) return path;
    }
    std::string best;
    int bestScore = INT_MAX;
    int budget = 3000;  // someone may point this at a huge tree
    std::error_code error;
    fs::recursive_directory_iterator entry(folder, fs::directory_options::skip_permission_denied,
                                           error);
    const fs::recursive_directory_iterator end;
    for (; !error && entry != end && budget > 0; entry.increment(error), --budget) {
        if (entry.depth() >= 4) entry.disable_recursion_pending();
        const fs::path& path = entry->path();
        if (path.stem() != name) continue;
        const std::string extension = path.extension().string();
        if (std::ranges::find(extensions, extension) == std::end(extensions)) continue;
        if (!isFile(path.string())) continue;
        const int score = folderScore(path.lexically_relative(folder));
        if (score < bestScore) {
            best = path.string();
            bestScore = score;
        }
    }
    return best;
}

}  // namespace

Icons::Icons(std::string theme, int size) : theme_(theme.empty() ? gtkTheme() : std::move(theme)), size_(size) {
    const std::string home = environment("HOME", "");
    bases_.push_back(environment("XDG_DATA_HOME", home + "/.local/share") + "/icons");
    bases_.push_back(home + "/.icons");
    const std::string data = environment("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
    for (std::size_t start = 0; start <= data.size();) {
        std::size_t end = data.find(':', start);
        if (end == std::string::npos) end = data.size();
        if (end > start) bases_.push_back(data.substr(start, end - start) + "/icons");
        start = end + 1;
    }
    // A session started by the compositor may not have the folders a login shell has: add the
    // usual ones (Flatpak's exports, the system's).
    for (const std::string& extra :
         {home + "/.local/share/flatpak/exports/share/icons", std::string("/var/lib/flatpak/exports/share/icons"),
          std::string("/usr/local/share/icons"), std::string("/usr/share/icons"), home + "/.nix-profile/share/icons",
          "/etc/profiles/per-user/" + environment("USER", "") + "/share/icons", std::string("/run/current-system/sw/share/icons")}) {
        if (std::find(bases_.begin(), bases_.end(), extra) == bases_.end()) bases_.push_back(extra);
    }
}

std::shared_ptr<Image> Icons::named(const std::string& name, const std::string& extra) {
    const Sized sized(size_);
    if (name.empty() || name.size() > 4096) return nullptr;
    std::string wanted = name;
    if (wanted.starts_with("file://")) wanted.erase(0, 7);

    std::string path;
    if (wanted.starts_with('/')) {
        path = wanted;
    } else {
        // Some programs add the file ending to a theme name.
        for (const char* extension : extensions) {
            if (wanted.ends_with(extension)) wanted.resize(wanted.size() - 4);
        }
        if (!plainName(wanted)) return nullptr;
        if (extra.starts_with('/')) {
            path = findBelow(extra, wanted);
            if (path.empty() && !wanted.ends_with("-symbolic"))
                path = findBelow(extra, wanted + "-symbolic");
        }
        if (path.empty()) path = find(wanted);
        // Some themes only have the one-colour kind.
        if (path.empty() && !wanted.ends_with("-symbolic")) path = find(wanted + "-symbolic");
    }
    if (path.empty()) return nullptr;

    auto image = iconFromBytes(readFile(path), path.ends_with(".svg"));
    if (image && fs::path(path).stem().string().ends_with("-symbolic"))
        recolour(*image, theme::onSurface);
    return image;
}

std::string Icons::find(const std::string& name) {
    if (const auto known = found_.find(name); known != found_.end()) {
        if (known->second.empty() || isFile(known->second)) return known->second;
    }
    std::string path = search(name);
    // A program installed since may have brought a folder, or a theme, that was not there.
    if (const auto now = std::chrono::steady_clock::now(); path.empty() && now - listed_ > std::chrono::seconds(30)) {
        themes_.clear();
        listed_ = now;
        path = search(name);
    }
    // Loose icons that belong to no theme.
    if (path.empty()) {
        std::vector<std::string> folders = bases_;
        for (const std::string& base : bases_) {
            if (base.ends_with("/icons"))
                folders.push_back(base.substr(0, base.size() - 6) + "/pixmaps");
        }
        folders.push_back("/usr/share/pixmaps");
        for (const std::string& folder : folders) {
            for (const char* extension : extensions) {
                const std::string candidate = folder + "/" + name + extension;
                if (path.empty() && isFile(candidate)) path = candidate;
            }
        }
    }
    // A missing icon is looked for again next time: it may get installed.
    if (!path.empty() && found_.size() < 512) found_[name] = path;
    return path;
}

std::string Icons::search(const std::string& name) {
    if (themes_.empty()) listed_ = std::chrono::steady_clock::now();
    for (const Theme* theme : chain())
        if (std::string path = findIn(*theme, name); !path.empty()) return path;
    return "";
}

std::vector<const Icons::Theme*> Icons::chain() {
    std::vector<const Theme*> result;
    std::set<std::string> seen;
    // Depth first, as the icon theme specification asks.
    const auto add = [&](const auto& self, const std::string& name, int depth) -> void {
        if (!plainName(name) || depth > 8 || !seen.insert(name).second) return;
        const Theme& theme = load(name);
        result.push_back(&theme);
        for (const std::string& parent : theme.inherits) {
            if (parent != "hicolor") self(self, parent, depth + 1);
        }
    };
    add(add, theme_, 0);
    // Complete themes that fill the gaps, then the one every program installs to.
    add(add, "Adwaita", 0);
    add(add, "breeze-dark", 0);
    add(add, "hicolor", 0);
    return result;
}

const Icons::Theme& Icons::load(const std::string& name) {
    if (const auto known = themes_.find(name); known != themes_.end()) return known->second;
    Theme& theme = themes_[name];

    GKeyFile* index = nullptr;
    for (const std::string& base : bases_) {
        const std::string root = base + "/" + name;
        std::error_code error;
        if (!fs::is_directory(root, error)) continue;
        theme.roots.push_back(root);
        if (index || !isFile(root + "/index.theme")) continue;
        index = g_key_file_new();
        g_key_file_set_list_separator(index, ',');
        if (!g_key_file_load_from_file(index, (root + "/index.theme").c_str(), G_KEY_FILE_NONE,
                                       nullptr)) {
            g_key_file_free(index);
            index = nullptr;
        }
    }
    if (!index) return theme;

    const auto list = [&](const char* group, const char* key) {
        std::vector<std::string> values;
        gsize count = 0;
        if (gchar** items = g_key_file_get_string_list(index, group, key, &count, nullptr)) {
            for (gsize i = 0; i < count; ++i) {
                if (*items[i]) values.emplace_back(g_strstrip(items[i]));
            }
            g_strfreev(items);
        }
        return values;
    };
    theme.inherits = list("Icon Theme", "Inherits");
    for (const std::string& path : list("Icon Theme", "Directories")) {
        if (theme.directories.size() >= 1000) break;
        const char* group = path.c_str();
        const auto number = [&](const char* key, int fallback) {
            GError* error = nullptr;
            const int value = g_key_file_get_integer(index, group, key, &error);
            if (!error) return value;
            g_error_free(error);
            return fallback;
        };
        Directory directory;
        directory.path = path;
        directory.size = number("Size", 0);
        if (directory.size <= 0 || number("Scale", 1) != 1) continue;
        directory.minimum = number("MinSize", directory.size);
        directory.maximum = number("MaxSize", directory.size);
        directory.threshold = number("Threshold", 2);
        if (gchar* type = g_key_file_get_string(index, group, "Type", nullptr)) {
            if (std::string_view(type) == "Fixed") directory.type = Directory::Type::Fixed;
            if (std::string_view(type) == "Scalable") directory.type = Directory::Type::Scalable;
            g_free(type);
        }
        theme.directories.push_back(std::move(directory));
    }
    g_key_file_free(index);
    listFolders(theme);
    return theme;
}

// Most of the folders a theme names are not there in most of the places it may be in. Asking for every
// icon in each of them would be thousands of questions to the file system, so that is asked once.
void Icons::listFolders(Theme& theme) const {
    std::vector<std::pair<int, const Directory*>> order;
    order.reserve(theme.directories.size());
    const int wanted = size_ / 2;  // at 2x scale
    for (const Directory& directory : theme.directories) {
        int low = directory.size, high = directory.size;
        if (directory.type == Directory::Type::Scalable) {
            low = directory.minimum;
            high = directory.maximum;
        } else if (directory.type == Directory::Type::Threshold) {
            low -= directory.threshold;
            high += directory.threshold;
        }
        const int distance = std::max({0, low - wanted, wanted - high});
        // Of two equally far, the larger one scales better.
        order.emplace_back(2 * distance + (high < wanted ? 1 : 0), &directory);
    }
    std::ranges::stable_sort(order, {}, [](const auto& entry) { return entry.first; });
    theme.folders.clear();
    for (const auto& [score, directory] : order) {
        for (const std::string& root : theme.roots) {
            std::string folder = root + "/" + directory->path + "/";
            struct stat info{};
            if (stat(folder.c_str(), &info) == 0 && S_ISDIR(info.st_mode)) theme.folders.push_back(std::move(folder));
        }
    }
}

// The file of the size nearest to the wanted one.
std::string Icons::findIn(const Theme& theme, const std::string& name) const {
    for (const std::string& folder : theme.folders) {
        for (const char* extension : extensions) {
            std::string path = folder + name + extension;
            if (isFile(path)) return path;
        }
    }
    return "";
}

std::shared_ptr<Image> iconFromBytes(const std::vector<unsigned char>& bytes, bool svg) {
    if (bytes.empty() || bytes.size() > maxBytes) return nullptr;
    // A drawing may begin with a comment too long for guessing the format.
    GdkPixbufLoader* loader = svg ? gdk_pixbuf_loader_new_with_type("svg", nullptr) : nullptr;
    if (!loader) loader = gdk_pixbuf_loader_new();
    g_signal_connect(loader, "size-prepared", G_CALLBACK(onSizeKnown), nullptr);
    const bool written = gdk_pixbuf_loader_write(loader, bytes.data(), bytes.size(), nullptr);
    // The loader must be closed even after a failed write.
    const bool closed = gdk_pixbuf_loader_close(loader, nullptr);
    GdkPixbuf* pixbuf = written && closed ? gdk_pixbuf_loader_get_pixbuf(loader) : nullptr;

    std::shared_ptr<Image> image;
    if (pixbuf && gdk_pixbuf_get_bits_per_sample(pixbuf) == 8) {
        const int width = gdk_pixbuf_get_width(pixbuf);
        const int height = gdk_pixbuf_get_height(pixbuf);
        const int channels = gdk_pixbuf_get_n_channels(pixbuf);
        const int stride = gdk_pixbuf_get_rowstride(pixbuf);
        const guchar* source = gdk_pixbuf_read_pixels(pixbuf);
        const int size = std::max(width, height);
        if (width > 0 && height > 0 && size <= largestSent && (channels == 3 || channels == 4)) {
            image = blank(size);
            for (int y = 0; y < height; ++y) {
                const guchar* in = source + static_cast<std::size_t>(y) * stride;
                unsigned char* out =
                    &image->pixels[(static_cast<std::size_t>(y + (size - height) / 2) * size +
                                    (size - width) / 2) *
                                   4];
                for (int x = 0; x < width; ++x, in += channels, out += 4) {
                    const int alpha = channels == 4 ? in[3] : 255;
                    for (int c = 0; c < 3; ++c) out[c] = scaled(in[c], alpha);
                    out[3] = static_cast<unsigned char>(alpha);
                }
            }
        }
    }
    g_object_unref(loader);  // owns the pixbuf
    return image;
}

std::shared_ptr<Image> iconFromArgb(const unsigned char* data, std::size_t length, int width,
                                    int height) {
    if (!data || width <= 0 || height <= 0 || width > largestSent || height > largestSent ||
        length != static_cast<std::size_t>(width) * height * 4)
        return nullptr;
    const int size = std::max(width, height);
    auto image = blank(size);
    for (int y = 0; y < height; ++y) {
        unsigned char* out =
            &image->pixels[(static_cast<std::size_t>(y + (size - height) / 2) * size +
                            (size - width) / 2) *
                           4];
        for (int x = 0; x < width; ++x, data += 4, out += 4) {
            const int alpha = data[0];
            for (int c = 0; c < 3; ++c) out[c] = scaled(data[c + 1], alpha);
            out[3] = static_cast<unsigned char>(alpha);
        }
    }
    return size > 2 * iconSize ? shrunk(*image, iconSize) : image;
}

void addOverlay(Image& icon, const Image& overlay) {
    const int size = std::max(1, icon.size / 2);
    const auto small = shrunk(overlay, size);
    const int corner = icon.size - size;
    for (int y = 0; y < size; ++y) {
        for (int x = 0; x < size; ++x) {
            blend(&icon.pixels[(static_cast<std::size_t>(corner + y) * icon.size + corner + x) * 4],
                  &small->pixels[(static_cast<std::size_t>(y) * size + x) * 4]);
        }
    }
}

void addDot(Image& icon, const theme::Color& color) {
    const float radius = icon.size * 0.2f;
    const float centreX = icon.size - radius;
    const float centreY = radius;
    for (int y = 0; y < icon.size; ++y) {
        for (int x = 0; x < icon.size; ++x) {
            const float distance = std::hypot(x + 0.5f - centreX, y + 0.5f - centreY);
            unsigned char* pixel =
                &icon.pixels[(static_cast<std::size_t>(y) * icon.size + x) * 4];
            // A clear ring sets the dot apart from the icon.
            const float gap = std::clamp(radius * 1.45f - distance + 0.5f, 0.0f, 1.0f);
            for (int c = 0; c < 4; ++c)
                pixel[c] = static_cast<unsigned char>(pixel[c] * (1 - gap) + 0.5f);
            const float cover = std::clamp(radius - distance + 0.5f, 0.0f, 1.0f);
            if (cover <= 0) continue;
            const int alpha = static_cast<int>(cover * 255 + 0.5f);
            const unsigned char dot[4] = {
                scaled(static_cast<int>(color.r * 255 + 0.5f), alpha),
                scaled(static_cast<int>(color.g * 255 + 0.5f), alpha),
                scaled(static_cast<int>(color.b * 255 + 0.5f), alpha),
                static_cast<unsigned char>(alpha)};
            blend(pixel, dot);
        }
    }
}

// ---- Applications --------------------------------------------------------

namespace {

constexpr std::size_t maxDesktopEntry = 256 * 1024;
constexpr std::size_t maxEntries = 6000;
constexpr std::size_t maxCached = 128;
constexpr auto retryAfter = std::chrono::seconds(60);

std::string lower(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

std::string trimmed(const std::string& text) {
    const auto begin = text.find_first_not_of(" \t\r");
    if (begin == std::string::npos) return "";
    return text.substr(begin, text.find_last_not_of(" \t\r") - begin + 1);
}

// The folders that hold desktop entries, the user's first.
std::vector<std::string> applicationFolders() {
    const std::string home = environment("HOME", "");
    std::vector<std::string> folders;
    folders.push_back(environment("XDG_DATA_HOME", home + "/.local/share") + "/applications");
    folders.push_back(home + "/.local/share/flatpak/exports/share/applications");
    folders.push_back("/var/lib/flatpak/exports/share/applications");
    const std::string dirs = environment("XDG_DATA_DIRS", "/usr/local/share:/usr/share");
    std::size_t start = 0;
    while (start <= dirs.size()) {
        const std::size_t end = std::min(dirs.find(':', start), dirs.size());
        if (end > start) folders.push_back(dirs.substr(start, end - start) + "/applications");
        start = end + 1;
    }
    return folders;
}

}  // namespace

void AppIcons::scan() {
    scanned_ = std::chrono::steady_clock::now();
    iconOf_.clear();
    looseIconOf_.clear();
    std::size_t seen = 0;
    for (const std::string& folder : applicationFolders()) {
        std::error_code error;
        fs::recursive_directory_iterator walk(folder, fs::directory_options::skip_permission_denied,
                                              error);
        for (; !error && walk != fs::recursive_directory_iterator(); walk.increment(error)) {
            if (walk.depth() > 2) {
                walk.disable_recursion_pending();
                continue;
            }
            const fs::path& path = walk->path();
            if (path.extension() != ".desktop" || ++seen > maxEntries) continue;
            const std::string name = path.string();
            struct stat info{};
            if (stat(name.c_str(), &info) != 0 || !S_ISREG(info.st_mode) ||
                static_cast<std::size_t>(info.st_size) > maxDesktopEntry)
                continue;
            const std::vector<unsigned char> bytes = readFile(name);

            // Only the "Desktop Entry" group counts.
            std::string icon, wmClass, entryName, exec;
            bool inside = false;
            std::size_t at = 0;
            while (at < bytes.size()) {
                std::size_t end = at;
                while (end < bytes.size() && bytes[end] != '\n') ++end;
                const std::string line =
                    trimmed(std::string(bytes.begin() + at, bytes.begin() + end));
                at = end + 1;
                if (line.empty() || line[0] == '#') continue;
                if (line[0] == '[') {
                    inside = line == "[Desktop Entry]";
                    continue;
                }
                if (!inside) continue;
                const std::size_t equals = line.find('=');
                if (equals == std::string::npos) continue;
                const std::string key = trimmed(line.substr(0, equals));
                if (key == "Icon") icon = trimmed(line.substr(equals + 1));
                if (key == "StartupWMClass") wmClass = trimmed(line.substr(equals + 1));
                if (key == "Name") entryName = trimmed(line.substr(equals + 1));
                if (key == "Exec") exec = trimmed(line.substr(equals + 1));
            }
            if (icon.empty()) continue;

            // The first of two entries for a name wins, so the user's own do.
            const std::string stem = lower(path.stem().string());
            iconOf_.emplace(stem, icon);
            // org.mozilla.firefox is also known as firefox.
            const std::size_t dot = stem.rfind('.');
            if (dot != std::string::npos && dot + 1 < stem.size())
                iconOf_.emplace(stem.substr(dot + 1), icon);
            if (!wmClass.empty()) iconOf_.emplace(lower(wmClass), icon);
            // Weaker clues, for a window class no entry names: the entry's Name and its program.
            if (!entryName.empty()) looseIconOf_.emplace(lower(entryName), icon);
            if (!exec.empty()) {
                const std::size_t space = exec.find(' ');
                std::string program = exec.substr(0, space);
                const std::size_t slash = program.rfind('/');
                if (slash != std::string::npos) program = program.substr(slash + 1);
                if (!program.empty()) looseIconOf_.emplace(lower(program), icon);
            }
        }
    }
}

std::shared_ptr<const Image> AppIcons::look(const std::string& appId, const std::string& key) {
    std::vector<std::string> names;
    if (const auto entry = iconOf_.find(key); entry != iconOf_.end()) names.push_back(entry->second);
    names.push_back(key);
    names.push_back(appId);
    // Steam's games have no entry of their own, but Steam installs their icons.
    if (key.starts_with("steam_app_")) names.push_back("steam_icon_" + key.substr(10));
    for (const std::string& name : names) {
        if (std::shared_ptr<Image> icon = icons_.named(name)) return icon;
    }
    // Reverse-DNS classes (com.mojang.minecraft): the last part is the app's name, which an entry
    // may carry as its Name or program ("Minecraft Launcher", minecraft-launcher).
    const std::size_t dot = key.rfind('.');
    if (dot != std::string::npos && dot + 1 < key.size()) {
        const std::string last = key.substr(dot + 1);
        if (const auto entry = iconOf_.find(last); entry != iconOf_.end())
            if (std::shared_ptr<Image> icon = icons_.named(entry->second)) return icon;
        if (std::shared_ptr<Image> icon = icons_.named(last)) return icon;
        for (const auto& [name, iconName] : looseIconOf_) {
            if (name == last || name.starts_with(last + "-") || name.starts_with(last + " "))
                if (std::shared_ptr<Image> icon = icons_.named(iconName)) return icon;
        }
        if (std::shared_ptr<Image> icon = icons_.named(last + "-launcher")) return icon;
    }
    return nullptr;
}

namespace {

// A file under /proc: it says it is empty, so it is read until it ends (and not past a limit).
std::vector<unsigned char> readProc(const std::string& path) {
    std::vector<unsigned char> bytes;
    if (std::FILE* file = std::fopen(path.c_str(), "rb")) {
        unsigned char chunk[4096];
        std::size_t got;
        while (bytes.size() < 256 * 1024 && (got = std::fread(chunk, 1, sizeof chunk, file)) > 0)
            bytes.insert(bytes.end(), chunk, chunk + got);
        std::fclose(file);
    }
    return bytes;
}

// The parts of a /proc text file that are separated by NULs (environ, cmdline).
std::vector<std::string> nulSeparated(const std::vector<unsigned char>& bytes) {
    std::vector<std::string> parts;
    std::size_t at = 0;
    while (at < bytes.size()) {
        std::size_t end = at;
        while (end < bytes.size() && bytes[end] != '\0') ++end;
        parts.emplace_back(bytes.begin() + at, bytes.begin() + end);
        at = end + 1;
    }
    return parts;
}

int parentPid(int pid) {
    const std::vector<unsigned char> stat = readProc("/proc/" + std::to_string(pid) + "/stat");
    const std::string text(stat.begin(), stat.end());
    const std::size_t close = text.rfind(')');
    if (close == std::string::npos) return 0;
    int parent = 0;
    char state = 0;
    if (std::sscanf(text.c_str() + close + 1, " %c %d", &state, &parent) != 2) return 0;
    return parent;
}

bool allDigits(const std::string& text) {
    return !text.empty() && text.size() < 12 && text != "0" &&
           std::all_of(text.begin(), text.end(), [](unsigned char c) { return std::isdigit(c); });
}

// The game id Steam gave a process or what started it, or "": in its environment
// (SteamAppId, SteamGameId), or in the command line of Steam's launcher for the game
// ("... SteamLaunch AppId=960090 -- ...").
std::string steamIdOf(int pid, std::string* source = nullptr) {
    for (int step = 0; step < 8 && pid > 1; ++step, pid = parentPid(pid)) {
        const std::string base = "/proc/" + std::to_string(pid);
        std::string found;
        for (const std::string& entry : nulSeparated(readProc(base + "/environ"))) {
            for (const char* name : {"SteamAppId=", "SteamGameId="}) {
                const std::string prefix = name;
                if (entry.starts_with(prefix) && found.empty()) found = entry.substr(prefix.size());
            }
        }
        if (allDigits(found)) {
            if (source) *source = "environment of process " + std::to_string(pid);
            return found;
        }
        for (const std::string& argument : nulSeparated(readProc(base + "/cmdline"))) {
            if (argument.starts_with("AppId=") && allDigits(argument.substr(6))) {
                if (source) *source = "command line of process " + std::to_string(pid);
                return argument.substr(6);
            }
        }
    }
    return "";
}

std::string baseName(const std::string& path) {
    const std::size_t slash = path.rfind('/');
    return slash == std::string::npos ? path : path.substr(slash + 1);
}

// Programs that say nothing about what is running under them.
bool unhelpfulProgram(const std::string& name) {
    static const std::set<std::string> skip = {
        "java", "bash", "sh", "dash", "zsh", "fish", "nu", "systemd", "init", "hyprland", "sway", "login",
        "sshd", "dbus-daemon", "dbus-run-session", "python", "python3", "node", "perl", "ruby", "env",
        "steam", "steamwebhelper", "wine", "wine64", "wine-preloader", "wineserver", "reaper", "proton",
        "gamescope", "gamemoderun", "mangohud", "kitty", "alacritty", "foot", "footclient", "wezterm",
        "konsole", "xterm", "tmux", "screen", "ghostty", "gnome-terminal-", "sudo", "su", "uwsm", "app2unit",
        "bwrap", "pressure-vessel", "xdg-desktop-portal", "hyprctl", "hyprland-run", "flatpak", "bubblewrap",
        "shell-new", "newshell"};
    return name.empty() || skip.contains(name) || name.starts_with("python") ||
           name.starts_with("pressure-vessel") || name.starts_with("srt-") || name.starts_with("wine");
}

// Rounds the corners, as those of icons are.
void roundOff(Image& image) {
    const float size = static_cast<float>(image.size), radius = size * 0.2f;
    for (int y = 0; y < image.size; ++y) {
        for (int x = 0; x < image.size; ++x) {
            const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
            const float dx = std::max({radius - px, px - (size - radius), 0.0f}), dy = std::max({radius - py, py - (size - radius), 0.0f});
            const float keep = std::clamp(radius - std::hypot(dx, dy) + 0.5f, 0.0f, 1.0f);
            if (keep >= 1) continue;
            for (int c = 0; c < 4; ++c) {
                unsigned char& value = image.pixels[static_cast<std::size_t>(y * image.size + x) * 4 + static_cast<std::size_t>(c)];
                value = static_cast<unsigned char>(static_cast<float>(value) * keep + 0.5f);
            }
        }
    }
}

// The middle of a picture as a square, for a game that has only a cover to show.
std::shared_ptr<Image> croppedSquare(const std::string& path) {
    GdkPixbuf* whole = gdk_pixbuf_new_from_file(path.c_str(), nullptr);
    if (!whole) return nullptr;
    const int width = gdk_pixbuf_get_width(whole);
    const int height = gdk_pixbuf_get_height(whole);
    const int side = std::min(width, height);
    std::shared_ptr<Image> image;
    if (side >= 16) {
        // A cover keeps its art above the middle; a header has it in the middle.
        const int top = height > width ? (height - side) / 3 : 0;
        const int left = (width - side) / 2;
        if (GdkPixbuf* part = gdk_pixbuf_new_subpixbuf(whole, left, top, side, side)) {
            gchar* data = nullptr;
            gsize length = 0;
            if (gdk_pixbuf_save_to_buffer(part, &data, &length, "png", nullptr, nullptr)) {
                image = iconFromBytes(std::vector<unsigned char>(data, data + length));
                if (image) roundOff(*image);
                g_free(data);
            }
            g_object_unref(part);
        }
    }
    g_object_unref(whole);
    return image;
}

}  // namespace

// The first of a process's ancestors (itself included) that is a program an installed entry
// names: a Java game started by its launcher gets the launcher's icon.
std::shared_ptr<const Image> AppIcons::byProcess(int pid, std::string* note) {
    int walked = 0;
    for (; pid > 1 && walked < 6; pid = parentPid(pid), ++walked) {
        const std::string base = "/proc/" + std::to_string(pid);
        std::vector<std::string> names;
        const std::vector<std::string> command = nulSeparated(readProc(base + "/cmdline"));
        if (!command.empty()) names.push_back(baseName(command.front()));
        std::error_code error;
        const fs::path exe = fs::read_symlink(base + "/exe", error);
        if (!error) names.push_back(exe.filename().string());
        const std::vector<unsigned char> comm = readProc(base + "/comm");
        std::string commName(comm.begin(), comm.end());
        while (!commName.empty() && (commName.back() == '\n' || commName.back() == '\0')) commName.pop_back();
        names.push_back(commName);
        for (const std::string& raw : names) {
            const std::string name = lower(programName(raw));
            if (unhelpfulProgram(name)) continue;
            if (note) *note += "  process " + std::to_string(pid) + " is \"" + name + "\"\n";
            const auto entry = iconOf_.find(name);
            if (entry != iconOf_.end())
                if (std::shared_ptr<Image> icon = icons_.named(entry->second)) return icon;
            for (const auto& [loose, iconName] : looseIconOf_) {
                // A comm name is cut at 15 characters, so a longer name starts with it.
                if (loose == name || name.starts_with(loose) || loose.starts_with(name + "-") ||
                    (name.size() >= 15 && loose.starts_with(name)))
                    if (loose.size() >= 4)
                        if (std::shared_ptr<Image> icon = icons_.named(iconName)) return icon;
            }
        }
        // A game Java runs often names itself on its command line.
        for (const std::string& argument : command) {
            if (lower(argument).find("minecraft") != std::string::npos) {
                for (const char* name : {"minecraft-launcher", "minecraft", "minecraft-icon"})
                    if (std::shared_ptr<Image> icon = icons_.named(name)) return icon;
                for (const auto& [loose, iconName] : looseIconOf_)
                    if (loose.starts_with("minecraft"))
                        if (std::shared_ptr<Image> icon = icons_.named(iconName)) return icon;
                break;
            }
        }
    }
    return nullptr;
}

// A Steam game's icon: the one Steam installs in the icon theme, or in its library cache.
std::shared_ptr<const Image> AppIcons::steamGame(const std::string& id, std::string* note) {
    if (std::shared_ptr<Image> icon = icons_.named("steam_icon_" + id)) {
        if (note) *note += "  found steam_icon_" + id + " in the icon theme\n";
        return icon;
    }
    if (note) *note += "  no steam_icon_" + id + " in any icon theme\n";
    // For the dock and the desktop a tiny square picture is the last choice, after the middle of the cover.
    const int enough = size_ > 64 ? smallestLarge : 16;
    std::shared_ptr<Image> tiny;
    const std::string home = environment("HOME", "");
    for (const std::string& steam : {home + "/.local/share/Steam", home + "/.steam/steam", home + "/.steam/root",
                                     home + "/.var/app/com.valvesoftware.Steam/.local/share/Steam",
                                     home + "/.var/app/com.valvesoftware.Steam/data/Steam"}) {
        const std::string cache = steam + "/appcache/librarycache";
        std::error_code error;
        if (!fs::is_directory(cache, error)) continue;
        const std::string old = cache + "/" + id + "_icon.jpg";
        if (isFile(old))
            if (auto icon = iconFromBytes(readFile(old))) {
                if (icon->size >= enough) return icon;
                tiny = icon;
            }
        // Newer Steam keeps a game's pictures in a folder of its own: the icon is the square one.
        // (A picture is measured from its header: decoding pads every picture to a square.)
        int tried = 0;
        std::string listing;
        for (fs::recursive_directory_iterator walk(cache + "/" + id, error);
             !error && walk != fs::recursive_directory_iterator() && tried < 60; walk.increment(error)) {
            const fs::path& path = walk->path();
            const std::string extension = path.extension().string();
            if (extension != ".jpg" && extension != ".png") continue;
            ++tried;
            int width = 0, height = 0;
            if (!gdk_pixbuf_get_file_info(path.c_str(), &width, &height)) continue;
            listing += "    " + path.filename().string() + " " + std::to_string(width) + "x" + std::to_string(height) + "\n";
            if (width != height || width < 16 || width > 512) continue;
            if (auto icon = iconFromBytes(readFile(path.string()))) {
                if (note) *note += "  found a square picture " + path.string() + ", " + std::to_string(width) + " pixels\n";
                if (width >= enough) return icon;
                if (!tiny) tiny = icon;
            }
        }
        for (const char* cover : {"_library_600x900.jpg", "_header.jpg"})
            if (const std::string path = cache + "/" + id + cover; isFile(path))
                if (auto icon = croppedSquare(path)) return icon;
        if (note) *note += "  " + cache + "/" + id + ": " + std::to_string(tried) + " pictures, none square:\n" + listing;
        // No icon of its own: the middle of the cover will do.
        for (const char* cover : {"library_600x900.jpg", "header.jpg"}) {
            std::error_code none;
            for (fs::recursive_directory_iterator walk(cache + "/" + id, none);
                 !none && walk != fs::recursive_directory_iterator(); walk.increment(none)) {
                if (walk->path().filename() != cover) continue;
                if (auto icon = croppedSquare(walk->path().string())) {
                    if (note) *note += "  using the middle of " + walk->path().string() + "\n";
                    return icon;
                }
            }
        }
    }
    return tiny;
}

std::shared_ptr<const Image> AppIcons::forApp(const std::string& appId, int pid, std::string* note) {
    if (appId.empty() || appId.size() > 200) return nullptr;
    const Sized sized(size_);
    const std::string key = lower(appId);
    const auto now = std::chrono::steady_clock::now();
    if (!note) {
        if (const auto hit = found_.find(key + "|" + std::to_string(pid)); hit != found_.end()) return hit->second;
        if (const auto miss = missed_.find(key + "|" + std::to_string(pid));
            miss != missed_.end() && now - miss->second < retryAfter)
            return nullptr;
    }
    if (scanned_ == std::chrono::steady_clock::time_point{}) scan();

    std::shared_ptr<const Image> icon;
    // A Steam game, native or through Proton: its class says the id, else the process does.
    std::string id;
    if (key.starts_with("steam_app_") && allDigits(key.substr(10))) {
        id = key.substr(10);
        if (note) *note += "game id " + id + " from the class\n";
    }
    if (id.empty() && pid > 1) {
        std::string source;
        id = steamIdOf(pid, &source);
        if (note) *note += id.empty() ? "no Steam game id found for process " + std::to_string(pid) + "\n"
                                      : "game id " + id + " from the " + source + "\n";
    }
    if (!id.empty()) icon = steamGame(id, note);
    if (!icon) {
        icon = look(appId, key);
        if (note) *note += icon ? "found by the class in the icon theme or desktop entries\n"
                                : "class \"" + key + "\" matches no desktop entry or icon\n";
    }
    if (!icon && now - scanned_ > retryAfter) {
        scan();
        icon = look(appId, key);
    }
    if (!icon && pid > 1 && id.empty()) icon = byProcess(pid, note);
    if (note) *note += icon ? "result: an icon was found\n" : "result: no icon, a letter is shown\n";

    const std::string slot = key + "|" + std::to_string(pid);
    if (found_.size() >= maxCached) found_.clear();
    if (missed_.size() >= maxCached) missed_.clear();
    if (icon) {
        found_[slot] = icon;
    } else {
        missed_[slot] = now;
    }
    return icon;
}
