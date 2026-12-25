#include "steamicons.hpp"

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iterator>
#include <map>
#include <memory>

#include "art.hpp"

namespace {

constexpr std::string_view scheme = "steamicon:";

std::vector<std::string> steamFolders() {
    const char* value = std::getenv("HOME");
    const std::string home = value ? value : "";
    return {home + "/.local/share/Steam", home + "/.steam/steam", home + "/.steam/root",
            home + "/.var/app/com.valvesoftware.Steam/.local/share/Steam", home + "/.var/app/com.valvesoftware.Steam/data/Steam"};
}

bool number(std::string_view text) {
    return !text.empty() && text.size() < 11 && std::ranges::all_of(text, [](unsigned char c) { return std::isdigit(c); });
}

bool hash(std::string_view text) {
    return text.size() == 40 && std::ranges::all_of(text, [](unsigned char c) { return std::isxdigit(c); });
}

// A file as one piece of memory, read only where it is looked at: Steam's list can be large.
class Mapped {
public:
    explicit Mapped(const std::string& path) {
        const int fd = open(path.c_str(), O_RDONLY | O_CLOEXEC);
        if (fd < 0) return;
        struct stat info{};
        if (fstat(fd, &info) == 0 && S_ISREG(info.st_mode) && info.st_size > 0) {
            void* at = mmap(nullptr, static_cast<std::size_t>(info.st_size), PROT_READ, MAP_PRIVATE, fd, 0);
            if (at != MAP_FAILED) view_ = {static_cast<const char*>(at), static_cast<std::size_t>(info.st_size)};
        }
        close(fd);
    }
    ~Mapped() {
        if (!view_.empty()) munmap(const_cast<char*>(view_.data()), view_.size());
    }
    Mapped(const Mapped&) = delete;
    Mapped& operator=(const Mapped&) = delete;
    std::string_view view() const { return view_; }

private:
    std::string_view view_;
};

template <typename T>
bool readAt(std::string_view data, std::size_t at, T& out) {
    if (at > data.size() || data.size() - at < sizeof(T)) return false;
    std::memcpy(&out, data.data() + at, sizeof(T));
    return true;
}

}  // namespace

std::string steamGameIn(std::string_view command) {
    for (const std::string_view mark : {"steam://rungameid/", "steam://run/", "-applaunch "}) {
        const std::size_t at = command.find(mark);
        if (at == std::string_view::npos) continue;
        std::string_view rest = command.substr(at + mark.size());
        std::size_t end = 0;
        while (end < rest.size() && std::isdigit(static_cast<unsigned char>(rest[end]))) ++end;
        // Longer numbers are programs people added to Steam themselves: it has no pictures for those.
        if (number(rest.substr(0, end))) return std::string(rest.substr(0, end));
    }
    return "";
}

// The file: a header, then for every app its number, the length of what follows, 40 to 60 bytes about it and its
// settings as binary "KeyValues", where a text is a 1, its name and its value. Since version 29 names are numbers
// into a list of texts at the end of the file.
std::string steamIconHash(const std::string& appinfo, const std::string& game) {
    if (!number(game)) return "";
    const Mapped file(appinfo);
    const std::string_view data = file.view();
    std::uint32_t magic = 0;
    if (!readAt(data, 0, magic) || (magic & 0xffffff00U) != 0x07564400U) return "";
    const std::uint32_t version = magic & 0xffU;
    if (version < 0x27 || version > 0x29) return "";
    std::size_t at = 8, end = data.size();
    std::string mark("\x01", 1);
    if (version == 0x29) {
        std::int64_t names = 0;
        std::uint32_t count = 0;
        if (!readAt(data, 8, names) || names < 16 || static_cast<std::uint64_t>(names) >= data.size() ||
            !readAt(data, static_cast<std::size_t>(names), count))
            return "";
        at = 16;
        end = static_cast<std::size_t>(names);
        std::size_t name = end + 4;
        bool found = false;
        for (std::uint32_t i = 0; i < count && !found && name < data.size(); ++i) {
            const std::size_t stop = data.find('\0', name);
            if (stop == std::string_view::npos) break;
            if (data.substr(name, stop - name) == "clienticon") {
                mark.append(reinterpret_cast<const char*>(&i), sizeof i);
                found = true;
            }
            name = stop + 1;
        }
        if (!found) return "";
    } else {
        mark.append("clienticon", 11);  // with its end
    }
    const auto wanted = static_cast<std::uint32_t>(std::strtoul(game.c_str(), nullptr, 10));
    while (at + 8 <= end) {
        std::uint32_t id = 0, size = 0;
        if (!readAt(data, at, id) || !readAt(data, at + 4, size) || id == 0 || size > end - at - 8) return "";
        if (id == wanted) {
            const std::string_view about = data.substr(at + 8, size);
            for (std::size_t hit = about.find(mark); hit != std::string_view::npos; hit = about.find(mark, hit + 1)) {
                const std::string_view value = about.substr(hit + mark.size()).substr(0, 41);
                if (value.size() == 41 && value[40] == '\0' && hash(value.substr(0, 40))) return std::string(value.substr(0, 40));
            }
            return "";
        }
        at += 8 + static_cast<std::size_t>(size);
    }
    return "";
}

std::string steamIconUrl(const std::string& game) {
    static std::map<std::string, std::string> known;
    if (const auto found = known.find(game); found != known.end()) return found->second;
    std::string icon;
    for (const std::string& steam : steamFolders()) {
        icon = steamIconHash(steam + "/appcache/appinfo.vdf", game);
        if (!icon.empty()) break;
    }
    // One Steam does not know yet may be known after its next start; the shell's next start asks again.
    return known[game] = icon.empty() ? "" : std::string(scheme) + game + "/" + icon;
}

SteamIconPlaces steamIconPlaces(const std::string& url) {
    SteamIconPlaces places;
    if (!url.starts_with(scheme)) return places;
    const std::string rest = url.substr(scheme.size());
    const std::size_t slash = rest.find('/');
    if (slash == std::string::npos || !number(rest.substr(0, slash)) || !hash(rest.substr(slash + 1))) return places;
    const std::string name = rest.substr(slash + 1) + ".ico";
    for (const std::string& steam : steamFolders()) places.files.push_back(steam + "/steam/games/" + name);
    const char* cache = std::getenv("XDG_CACHE_HOME");
    const char* home = std::getenv("HOME");
    places.keep = (cache && *cache ? std::string(cache) : std::string(home ? home : "") + "/.cache") + "/newshell/steam-icons/" + name;
    places.files.push_back(places.keep);
    places.addresses = {"https://cdn.cloudflare.steamstatic.com/steamcommunity/public/images/apps/" + rest + ".ico",
                        "https://shared.fastly.steamstatic.com/community_assets/images/apps/" + rest + ".ico",
                        "https://shared.steamstatic.com/community_assets/images/apps/" + rest + ".ico"};
    return places;
}

namespace {

std::uint32_t half(const std::vector<unsigned char>& bytes, std::size_t at) { return static_cast<std::uint32_t>(bytes[at] | bytes[at + 1] << 8); }
std::uint32_t whole(const std::vector<unsigned char>& bytes, std::size_t at) { return half(bytes, at) | half(bytes, at + 2) << 16; }

struct IcoEntry {
    std::size_t at = 0, start = 0, length = 0;  // of the entry, and of its picture; no length: none
};

// Every picture, the largest first; of two of a size, the one with more colours.
std::vector<IcoEntry> entries(const std::vector<unsigned char>& bytes) {
    if (bytes.size() < 22 || half(bytes, 0) != 0 || half(bytes, 2) != 1) return {};
    const std::size_t count = half(bytes, 4);
    if (count == 0 || bytes.size() < 6 + 16 * count) return {};
    std::vector<std::pair<std::size_t, IcoEntry>> found;
    for (std::size_t i = 0; i < count && i < 64; ++i) {
        const std::size_t entry = 6 + 16 * i;
        const std::size_t length = whole(bytes, entry + 8), start = whole(bytes, entry + 12);
        if (length < 40 || start > bytes.size() || length > bytes.size() - start) continue;
        const std::size_t width = bytes[entry] ? bytes[entry] : 256;
        found.push_back({width * 64 + std::min<std::size_t>(half(bytes, entry + 6), 32), {entry, start, length}});
    }
    std::ranges::stable_sort(found, std::ranges::greater{}, [](const auto& one) { return one.first; });
    std::vector<IcoEntry> out;
    for (const auto& one : found) out.push_back(one.second);
    return out;
}

IcoEntry largest(const std::vector<unsigned char>& bytes) {
    const std::vector<IcoEntry> all = entries(bytes);
    return all.empty() ? IcoEntry{} : all.front();
}

bool isPng(const std::vector<unsigned char>& bytes, std::size_t at) {
    static constexpr unsigned char png[] = {0x89, 'P', 'N', 'G'};
    return bytes.size() - at >= 4 && std::equal(std::begin(png), std::end(png), bytes.begin() + static_cast<std::ptrdiff_t>(at));
}

}  // namespace

std::vector<std::vector<unsigned char>> picturesOfIco(const std::vector<unsigned char>& bytes) {
    std::vector<std::vector<unsigned char>> out;
    if (bytes.size() > 4 && (isPng(bytes, 0) || (bytes[0] == 0xff && bytes[1] == 0xd8))) return {bytes};
    for (const IcoEntry& entry : entries(bytes)) {
        const auto begin = bytes.begin() + static_cast<std::ptrdiff_t>(entry.start);
        const auto end = begin + static_cast<std::ptrdiff_t>(entry.length);
        if (isPng(bytes, entry.start)) {
            out.emplace_back(begin, end);
            continue;
        }
        std::vector<unsigned char> one{0, 0, 1, 0, 1, 0};
        const auto about = bytes.begin() + static_cast<std::ptrdiff_t>(entry.at);
        one.insert(one.end(), about, about + 12);
        one.insert(one.end(), {22, 0, 0, 0});
        one.insert(one.end(), begin, end);
        out.push_back(std::move(one));
    }
    return out;
}

// A bitmap without its file header, bottom row first and said to be twice as high: below the colours lies a mask
// with a bit for each clear pixel.
std::shared_ptr<Image> imageOfIco(const std::vector<unsigned char>& bytes) {
    const IcoEntry entry = largest(bytes);
    if (entry.length == 0 || isPng(bytes, entry.start)) return nullptr;
    const std::size_t head = whole(bytes, entry.start);
    const std::size_t width = whole(bytes, entry.start + 4), said = whole(bytes, entry.start + 8);
    const std::size_t height = said == width ? width : said / 2;  // some leave the mask out
    const std::size_t depth = half(bytes, entry.start + 14);
    if (head < 40 || head > entry.length || width == 0 || width > 1024 || height != width || whole(bytes, entry.start + 16) != 0) return nullptr;
    if (depth != 1 && depth != 4 && depth != 8 && depth != 24 && depth != 32) return nullptr;
    std::size_t colours = depth <= 8 ? whole(bytes, entry.start + 32) : 0;
    if (depth <= 8 && (colours == 0 || colours > (std::size_t{1} << depth))) colours = std::size_t{1} << depth;
    const std::size_t stride = (width * depth + 31) / 32 * 4, maskStride = (width + 31) / 32 * 4;
    const std::size_t palette = head, pixels = palette + colours * 4, mask = pixels + stride * height;
    if (mask > entry.length) return nullptr;
    const bool masked = mask + maskStride * height <= entry.length;
    const unsigned char* data = bytes.data() + entry.start;
    auto image = std::make_shared<Image>();
    image->size = static_cast<int>(width);
    image->pixels.resize(width * height * 4);
    bool anyAlpha = false;
    if (depth == 32)
        for (std::size_t i = 0; i < width * height && !anyAlpha; ++i) anyAlpha = data[pixels + i * 4 + 3] != 0;
    for (std::size_t y = 0; y < height; ++y) {
        const unsigned char* row = data + pixels + (height - 1 - y) * stride;
        const unsigned char* clear = data + mask + (height - 1 - y) * maskStride;
        unsigned char* out = image->pixels.data() + y * width * 4;
        for (std::size_t x = 0; x < width; ++x, out += 4) {
            const unsigned char* bgr = nullptr;
            unsigned alpha = 255;
            if (depth >= 24) {
                bgr = row + x * depth / 8;
                if (anyAlpha) alpha = bgr[3];
            } else {
                const std::size_t index = (row[x * depth / 8] >> (8 - depth - x * depth % 8)) & ((1U << depth) - 1);
                if (index >= colours) continue;
                bgr = data + palette + index * 4;
            }
            if (!anyAlpha && masked && (clear[x / 8] >> (7 - x % 8) & 1)) alpha = 0;
            for (int c = 0; c < 3; ++c) out[c] = static_cast<unsigned char>((bgr[2 - c] * alpha + 127) / 255);
            out[3] = static_cast<unsigned char>(alpha);
        }
    }
    return image;
}

std::string steamIconSteps(const std::string& game) {
    std::string out;
    std::string icon;
    for (const std::string& steam : steamFolders()) {
        const std::string list = steam + "/appcache/appinfo.vdf";
        if (access(list.c_str(), R_OK) != 0) continue;
        const std::string found = steamIconHash(list, game);
        out += "  " + list + ": " + (found.empty() ? "no icon named" : "icon " + found) + "\n";
        if (icon.empty()) icon = found;
    }
    if (icon.empty()) return out.empty() ? "  Steam's appinfo.vdf was not found\n" : out;
    const SteamIconPlaces places = steamIconPlaces(std::string(scheme) + game + "/" + icon);
    const auto about = [](const std::vector<unsigned char>& bytes) {
        std::string sizes;
        for (const IcoEntry& entry : entries(bytes))
            sizes += (sizes.empty() ? "" : ", ") + std::to_string(bytes[entry.at] ? bytes[entry.at] : 256) + (isPng(bytes, entry.start) ? " (PNG)" : " (bitmap)");
        const std::shared_ptr<Image> image = pictureOfIco(bytes);
        return (sizes.empty() ? "not an .ico" : "sizes " + sizes) + (image ? "; shown at " + std::to_string(image->size) + " pixels" : "; cannot be shown");
    };
    bool here = false;
    for (const std::string& file : places.files) {
        const Mapped mapped(file);
        if (mapped.view().empty()) continue;
        const std::vector<unsigned char> bytes(mapped.view().begin(), mapped.view().end());
        here |= pictureOfIco(bytes) != nullptr;
        out += "  " + file + ": " + about(bytes) + "\n";
    }
    if (here) return out;
    out += "  not on this computer, so it is fetched:\n";
    for (const std::string& address : places.addresses) {
        std::string problem;
        const std::vector<unsigned char> bytes = fetchPicture(address, problem);
        out += "  " + address + ": " + (bytes.empty() ? problem : about(bytes)) + "\n";
        if (pictureOfIco(bytes)) break;
    }
    return out;
}
