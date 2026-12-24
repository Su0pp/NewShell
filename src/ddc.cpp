#include "ddc.hpp"

#include <fcntl.h>
#include <linux/i2c-dev.h>
#include <linux/i2c.h>
#include <sys/eventfd.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <optional>
#include <set>
#include <utility>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using Bytes = std::vector<std::uint8_t>;

constexpr std::uint8_t edidAddress = 0x50, ddcAddress = 0x37;
constexpr std::uint8_t brightnessCode = 0x10;

// Tests put a socket per monitor in this folder; each packet is the address and the bytes.
const char* fakeFolder() { return std::getenv("NEWSHELL_DDC_FAKE"); }

// One end of an i2c bus.
class Bus {
public:
    explicit Bus(int number) {
        if (const char* folder = fakeFolder()) {
            fake_ = true;
            fd_ = socket(AF_UNIX, SOCK_SEQPACKET | SOCK_CLOEXEC, 0);
            sockaddr_un address{};
            address.sun_family = AF_UNIX;
            std::snprintf(address.sun_path, sizeof address.sun_path, "%s/i2c-%d", folder, number);
            if (connect(fd_, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0) {
                close(fd_);
                fd_ = -1;
            }
            return;
        }
        fd_ = open(("/dev/i2c-" + std::to_string(number)).c_str(), O_RDWR | O_CLOEXEC);
        error_ = fd_ < 0 ? errno : 0;
    }
    ~Bus() {
        if (fd_ >= 0) close(fd_);
    }
    Bus(const Bus&) = delete;
    Bus& operator=(const Bus&) = delete;

    bool ok() const { return fd_ >= 0; }
    int error() const { return error_; }

    bool write(std::uint8_t address, Bytes bytes) {
        if (fake_) {
            bytes.insert(bytes.begin(), {'w', address});
            return send(fd_, bytes.data(), bytes.size(), MSG_NOSIGNAL) == static_cast<ssize_t>(bytes.size());
        }
        i2c_msg message{address, 0, static_cast<__u16>(bytes.size()), bytes.data()};
        i2c_rdwr_ioctl_data data{&message, 1};
        return ioctl(fd_, I2C_RDWR, &data) >= 0;
    }
    std::optional<Bytes> read(std::uint8_t address, std::size_t size) {
        Bytes bytes(size);
        if (fake_) {
            const std::uint8_t ask[] = {'r', address, static_cast<std::uint8_t>(size)};
            if (send(fd_, ask, sizeof ask, MSG_NOSIGNAL) < 0) return std::nullopt;
            timeval limit{1, 0};
            setsockopt(fd_, SOL_SOCKET, SO_RCVTIMEO, &limit, sizeof limit);
            if (recv(fd_, bytes.data(), size, 0) <= 0) return std::nullopt;
            return bytes;
        }
        i2c_msg message{address, I2C_M_RD, static_cast<__u16>(size), bytes.data()};
        i2c_rdwr_ioctl_data data{&message, 1};
        if (ioctl(fd_, I2C_RDWR, &data) < 0) return std::nullopt;
        return bytes;
    }

private:
    int fd_ = -1;
    int error_ = 0;
    bool fake_ = false;
};

std::uint8_t checksum(std::uint8_t start, const Bytes& bytes, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) start ^= bytes[i];
    return start;
}

// The start of the monitor's own description of itself.
Bytes readEdid(Bus& bus) {
    if (!bus.write(edidAddress, {0})) return {};
    const std::optional<Bytes> edid = bus.read(edidAddress, 128);
    static constexpr std::uint8_t header[] = {0, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0};
    if (!edid || !std::equal(std::begin(header), std::end(header), edid->begin())) return {};
    return *edid;
}

struct Level {
    int now, most;
};

std::optional<Level> readLevel(Bus& bus) {
    // Monitors miss a question now and then, so it is asked a few times.
    for (int attempt = 0; attempt < 4; ++attempt) {
        if (attempt > 0) std::this_thread::sleep_for(80ms);
        Bytes ask = {0x51, 0x82, 0x01, brightnessCode};
        ask.push_back(checksum(ddcAddress << 1, ask, ask.size()));
        if (!bus.write(ddcAddress, ask)) continue;
        std::this_thread::sleep_for(50ms);
        const std::optional<Bytes> reply = bus.read(ddcAddress, 11);
        if (!reply) continue;
        const Bytes& r = *reply;
        // Source, length, "feature reply", no error, the feature asked about.
        if (r[1] != 0x88 || r[2] != 0x02 || r[4] != brightnessCode || r[10] != checksum(0x50, r, 10)) continue;
        if (r[3] != 0) return std::nullopt;  // it has no such setting
        const Level level{r[8] << 8 | r[9], r[6] << 8 | r[7]};
        if (level.most > 0) return level;
    }
    return std::nullopt;
}

bool writeLevel(Bus& bus, int value) {
    Bytes set = {0x51, 0x84, 0x03, brightnessCode, static_cast<std::uint8_t>(value >> 8), static_cast<std::uint8_t>(value & 0xff)};
    set.push_back(checksum(ddcAddress << 1, set, set.size()));
    for (int attempt = 0; attempt < 3; ++attempt) {
        if (bus.write(ddcAddress, set)) {
            std::this_thread::sleep_for(50ms);  // it wants that long before it is spoken to again
            return true;
        }
        std::this_thread::sleep_for(50ms);
    }
    return false;
}

// The i2c lines that belong to a graphics card. The others lead to memory sticks, sensors and the
// like, where even a harmless looking message has no business.
std::vector<int> graphicsBuses() {
    std::vector<int> buses;
    std::error_code error;
    if (const char* folder = fakeFolder()) {
        for (const auto& entry : fs::directory_iterator(folder, error))
            if (const std::string name = entry.path().filename().string(); name.starts_with("i2c-")) buses.push_back(std::atoi(name.c_str() + 4));
        std::ranges::sort(buses);
        return buses;
    }
    for (const auto& entry : fs::directory_iterator("/sys/bus/i2c/devices", error)) {
        const std::string name = entry.path().filename().string();
        if (!name.starts_with("i2c-")) continue;
        for (fs::path at = fs::canonical(entry.path(), error); at.has_relative_path(); at = at.parent_path()) {
            std::ifstream file(at / "class");
            std::string kind;
            if (!(file >> kind)) continue;  // not the PCI device yet
            if (kind.starts_with("0x03")) buses.push_back(std::atoi(name.c_str() + 4));
            if (kind.starts_with("0x")) break;
        }
    }
    std::ranges::sort(buses);
    return buses;
}

Bytes contents(const fs::path& path) {
    std::ifstream file(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()};
}

// What is plugged in, by its EDID: "DP-1" and so on.
std::vector<std::pair<std::string, Bytes>> connectors() {
    std::vector<std::pair<std::string, Bytes>> found;
    std::error_code error;
    const fs::path root = fakeFolder() ? fs::path(fakeFolder()) / "drm" : fs::path("/sys/class/drm");
    for (const auto& entry : fs::directory_iterator(root, error)) {
        const std::string name = entry.path().filename().string();
        const std::size_t dash = name.find('-');
        if (!name.starts_with("card") || dash == std::string::npos) continue;
        Bytes edid = contents(entry.path() / "edid");
        if (edid.size() < 128) continue;
        edid.resize(128);
        found.emplace_back(name.substr(dash + 1), std::move(edid));
    }
    return found;
}

}  // namespace

Ddc::Ddc() : event_(eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK)) {
    thread_ = std::thread([this] { work(); });
}

Ddc::~Ddc() {
    {
        std::lock_guard guard(lock_);
        stop_ = true;
    }
    wake_.notify_one();
    thread_.join();
    if (event_ >= 0) close(event_);
}

void Ddc::acknowledge() {
    std::uint64_t count = 0;
    if (::read(event_, &count, sizeof count) < 0) {}
}

std::vector<Ddc::Monitor> Ddc::monitors() const {
    std::lock_guard guard(lock_);
    return monitors_;
}

void Ddc::look() {
    {
        std::lock_guard guard(lock_);
        look_ = true;
    }
    wake_.notify_one();
}

void Ddc::set(const std::string& connector, float level) {
    level = std::clamp(level, 0.0f, 1.0f);
    {
        std::lock_guard guard(lock_);
        for (Monitor& monitor : monitors_) {
            if (!connector.empty() && monitor.connector != connector) continue;
            monitor.level = level;
            wishes_[monitor.connector] = level;
        }
    }
    wake_.notify_one();
}

std::vector<Ddc::Line> Ddc::find(bool say) {
    std::vector<Line> lines;
    std::vector<std::pair<std::string, Bytes>> plugged = connectors();
    // A laptop's own panel has a backlight, which is set another way.
    std::erase_if(plugged, [](const auto& entry) { return entry.first.starts_with("eDP") || entry.first.starts_with("LVDS"); });
    if (plugged.empty()) return lines;
    int refused = 0, missing = 0;
    std::set<std::string> taken;
    for (const int number : graphicsBuses()) {
        if (taken.size() == plugged.size()) break;
        Bus bus(number);
        if (!bus.ok()) {
            if (bus.error() == EACCES || bus.error() == EPERM) ++refused;
            if (bus.error() == ENOENT) ++missing;
            continue;
        }
        const Bytes edid = readEdid(bus);
        if (edid.empty()) continue;
        // Two of the same monitor differ in their serial number, which is part of it.
        const auto match = std::ranges::find_if(plugged, [&](const auto& entry) { return entry.second == edid && !taken.contains(entry.first); });
        if (match == plugged.end()) continue;
        const std::optional<Level> level = readLevel(bus);
        if (!level) {
            if (say) std::fprintf(stderr, "brightness: %s does not answer over DDC/CI (it may be switched off in the monitor's menu)\n", match->first.c_str());
            taken.insert(match->first);
            continue;
        }
        taken.insert(match->first);
        lines.push_back({number, match->first, level->most, level->now});
        if (say) std::fprintf(stderr, "brightness: %s on i2c-%d, %d of %d\n", match->first.c_str(), number, level->now, level->most);
    }
    if (say && lines.empty() && refused > 0)
        std::fprintf(stderr, "brightness: no permission for /dev/i2c-*; see \"Monitor brightness\" in the README\n");
    else if (say && lines.empty() && (missing > 0 || graphicsBuses().empty()))
        std::fprintf(stderr, "brightness: no /dev/i2c-*; load the i2c-dev module to set a monitor's brightness\n");
    return lines;
}

void Ddc::work() {
    std::vector<Line> lines;
    std::vector<std::string> seen;  // what was plugged in when `lines` was made
    bool tried = false;
    std::chrono::steady_clock::time_point searched{};
    while (true) {
        std::map<std::string, float> wishes;
        bool look = false;
        {
            std::unique_lock guard(lock_);
            wake_.wait(guard, [&] { return stop_ || look_ || !wishes_.empty(); });
            if (stop_ && wishes_.empty()) return;
            wishes = std::exchange(wishes_, {});
            look = std::exchange(look_, false) && !stop_;
        }
        for (const auto& [connector, level] : wishes) {
            for (Line& line : lines) {
                if (line.connector != connector) continue;
                const int value = static_cast<int>(std::lround(level * static_cast<float>(line.most)));
                if (value == line.now) continue;
                Bus bus(line.bus);
                if (bus.ok() && writeLevel(bus, value)) line.now = value;
            }
        }
        if (!look) continue;
        std::vector<std::string> plugged;
        for (const auto& [name, edid] : connectors()) plugged.push_back(name + std::string(edid.begin(), edid.end()));
        std::ranges::sort(plugged);
        // Everything is looked for again when something else is plugged in, and now and then while a
        // monitor did not answer (it may have been asleep).
        const bool again = lines.size() < plugged.size() && std::chrono::steady_clock::now() - searched > 60s;
        if (!tried || plugged != seen || again) {
            const bool changed = !tried || plugged != seen;
            tried = true;
            searched = std::chrono::steady_clock::now();
            lines = find(changed);
            seen = std::move(plugged);
        } else {
            for (Line& line : lines) {
                Bus bus(line.bus);
                if (!bus.ok()) continue;
                if (const std::optional<Level> level = readLevel(bus)) line.now = level->now;
            }
        }
        {
            std::lock_guard guard(lock_);
            std::vector<Monitor> found;
            for (const Line& line : lines) {
                Monitor monitor{line.connector, static_cast<float>(line.now) / static_cast<float>(line.most)};
                // One that was moved while it was being read keeps the newer value.
                if (const auto wish = wishes_.find(line.connector); wish != wishes_.end()) monitor.level = wish->second;
                found.push_back(std::move(monitor));
            }
            std::ranges::sort(found, {}, &Monitor::connector);
            monitors_ = std::move(found);
        }
        const std::uint64_t one = 1;
        if (::write(event_, &one, sizeof one) < 0) {}
    }
}
