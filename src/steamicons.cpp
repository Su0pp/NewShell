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
#include <map>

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
    places.addresses = {"https://shared.steamstatic.com/community_assets/images/apps/" + rest + ".ico",
                        "https://cdn.cloudflare.steamstatic.com/steamcommunity/public/images/apps/" + rest + ".ico"};
    return places;
}

std::vector<unsigned char> largestOfIco(std::vector<unsigned char> bytes) {
    const auto word = [&](std::size_t at) { return static_cast<std::uint32_t>(bytes[at] | bytes[at + 1] << 8); };
    const auto number = [&](std::size_t at) { return word(at) | word(at + 2) << 16; };
    if (bytes.size() < 22 || word(0) != 0 || word(2) != 1) return bytes;
    const std::size_t count = word(4);
    if (count == 0 || bytes.size() < 6 + 16 * count) return bytes;
    std::size_t best = 0, bestEntry = 0;
    for (std::size_t i = 0; i < count; ++i) {
        const std::size_t entry = 6 + 16 * i;
        const std::size_t length = number(entry + 8), start = number(entry + 12);
        if (length < 8 || start > bytes.size() || length > bytes.size() - start) continue;
        const std::size_t width = bytes[entry] ? bytes[entry] : 256;
        const std::size_t worth = width * 64 + word(entry + 6);  // of two of a size, the one with more colours
        if (worth > best) {
            best = worth;
            bestEntry = entry;
        }
    }
    if (best == 0) return bytes;
    const std::size_t length = number(bestEntry + 8), start = number(bestEntry + 12);
    const auto begin = bytes.begin() + static_cast<std::ptrdiff_t>(start);
    const auto end = begin + static_cast<std::ptrdiff_t>(length);
    static constexpr unsigned char png[] = {0x89, 'P', 'N', 'G'};
    if (std::equal(std::begin(png), std::end(png), begin)) return {begin, end};
    std::vector<unsigned char> one{0, 0, 1, 0, 1, 0};
    one.insert(one.end(), bytes.begin() + static_cast<std::ptrdiff_t>(bestEntry), bytes.begin() + static_cast<std::ptrdiff_t>(bestEntry) + 12);
    one.insert(one.end(), {22, 0, 0, 0});
    one.insert(one.end(), begin, end);
    return one;
}
