#include "watch.hpp"

#include <fcntl.h>
#include <linux/netlink.h>
#include <sys/socket.h>
#include <unistd.h>

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

namespace fs = std::filesystem;

namespace {

using namespace std::chrono_literals;

constexpr auto pollEvery = 200ms;  // the light is seen at most this long after the key (and each look wakes the shell)
constexpr auto scanEvery = 30s;

std::string readLine(const fs::path& path) {
    std::ifstream file(path);
    std::string line;
    std::getline(file, line);
    while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
    return line;
}

}  // namespace

// ---- Lock lights ---------------------------------------------------------------

LockLeds::LockLeds() {
    const char* custom = std::getenv("NEWSHELL_LEDS");
    directory_ = custom && *custom ? custom : "/sys/class/leds";
}

LockLeds::~LockLeds() { closeAll(); }

void LockLeds::closeAll() {
    for (auto& [key, list] : files_) {
        for (const int fd : list) ::close(fd);
    }
    files_.clear();
}

void LockLeds::scan() {
    scanned_ = Clock::now();
    closeAll();
    std::error_code error;
    for (const auto& entry : fs::directory_iterator(directory_, error)) {
        const std::string name = entry.path().filename().string();
        const auto at = name.rfind("::");
        if (at == std::string::npos) continue;
        const std::string kind = name.substr(at + 2);
        std::string key;
        if (kind == "capslock") key = "caps";
        else if (kind == "numlock") key = "num";
        else if (kind == "scrolllock") key = "scroll";
        else continue;
        const int fd = ::open((entry.path() / "brightness").c_str(), O_RDONLY | O_CLOEXEC);
        if (fd >= 0) files_[key].push_back(fd);
    }
}

bool LockLeds::lit(const std::string& key) {
    const auto found = files_.find(key);
    if (found == files_.end()) return false;
    for (const int fd : found->second) {
        char text[16];
        const ssize_t got = ::pread(fd, text, sizeof text - 1, 0);
        if (got < 0) {
            scanned_ = {};  // the light went away: look again at the next turn
            continue;
        }
        text[got] = 0;
        std::string value(text);
        while (!value.empty() && (value.back() == '\n' || value.back() == '\r' || value.back() == ' ')) value.pop_back();
        if (!value.empty() && value != "0") return true;
    }
    return false;
}

int LockLeds::timeout() const {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(next_ - Clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

std::vector<std::pair<std::string, bool>> LockLeds::poll() {
    std::vector<std::pair<std::string, bool>> changes;
    const auto now = Clock::now();
    if (now < next_) return changes;
    if (now - scanned_ >= scanEvery || scanned_ == Clock::time_point{}) scan();
    // With no lock lights at all (a virtual machine, some desktops) there is nothing to look at until the next scan.
    next_ = now + (files_.empty() ? scanEvery : pollEvery);
    for (const char* key : {"caps", "num", "scroll"}) {
        if (!files_.contains(key)) continue;
        const bool on = lit(key);
        const auto before = state_.find(key);
        if (before == state_.end()) {
            state_[key] = on;
            if (learned_) changes.emplace_back(key, on);  // a keyboard that appeared later
        } else if (before->second != on) {
            before->second = on;
            changes.emplace_back(key, on);
        }
    }
    learned_ = true;
    return changes;
}

// ---- USB -----------------------------------------------------------------------

UsbWatch::UsbWatch() {
    if (const char* custom = std::getenv("NEWSHELL_USB_FIFO"); custom && *custom) {
        fd_ = ::open(custom, O_RDWR | O_NONBLOCK | O_CLOEXEC);
        fifo_ = fd_ >= 0;
        return;
    }
    fd_ = ::socket(AF_NETLINK, SOCK_DGRAM | SOCK_CLOEXEC | SOCK_NONBLOCK, NETLINK_KOBJECT_UEVENT);
    if (fd_ < 0) return;
    sockaddr_nl address{};
    address.nl_family = AF_NETLINK;
    address.nl_groups = 1;  // the kernel's events
    if (::bind(fd_, reinterpret_cast<sockaddr*>(&address), sizeof address) < 0) {
        ::close(fd_);
        fd_ = -1;
        return;
    }
    scan();
}

UsbWatch::~UsbWatch() {
    if (fd_ >= 0) ::close(fd_);
}

// Remembers the names of what is plugged in now: once a device is unplugged its
// name can no longer be read.
void UsbWatch::scan() {
    std::error_code error;
    for (const auto& entry : fs::directory_iterator("/sys/bus/usb/devices", error)) {
        if (entry.path().filename().string().find(':') != std::string::npos) continue;  // an interface
        const fs::path real = fs::canonical(entry.path(), error);
        if (error) continue;
        const std::string name = readLine(real / "product");
        if (!name.empty()) names_[real.string().substr(4)] = name;  // without "/sys"
    }
}

void UsbWatch::note(Event event, std::vector<Event>& out) {
    // A device that shows up as several in a row, or flickers, counts once.
    const auto now = std::chrono::steady_clock::now();
    if (event.added == lastAdded_ && event.name == lastName_ && now - lastAt_ < 1s) return;
    lastAdded_ = event.added;
    lastName_ = event.name;
    lastAt_ = now;
    out.push_back(std::move(event));
}

void UsbWatch::handle(const std::string& message, std::vector<Event>& out) {
    std::map<std::string, std::string> fields;
    std::size_t at = message.find('\0');
    if (at == std::string::npos) return;
    ++at;  // past "add@/devices/..."
    while (at < message.size()) {
        const std::size_t end = message.find('\0', at);
        const std::string field = message.substr(at, end == std::string::npos ? end : end - at);
        const std::size_t equals = field.find('=');
        if (equals != std::string::npos) fields[field.substr(0, equals)] = field.substr(equals + 1);
        if (end == std::string::npos) break;
        at = end + 1;
    }
    if (fields["SUBSYSTEM"] != "usb" || fields["DEVTYPE"] != "usb_device") return;
    const std::string& action = fields["ACTION"];
    const std::string& path = fields["DEVPATH"];
    // Hubs are plumbing.
    if (fields["TYPE"].rfind("9/", 0) == 0) return;
    if (action == "add") {
        std::string name = readLine("/sys" + path + "/product");
        if (name.empty()) name = "USB device";
        names_[path] = name;
        note({true, name}, out);
    } else if (action == "remove") {
        const auto known = names_.find(path);
        if (known == names_.end()) return;  // never saw it arrive (a hub, say)
        note({false, known->second}, out);
        names_.erase(known);
    }
}

std::vector<UsbWatch::Event> UsbWatch::read() {
    std::vector<Event> out;
    if (fd_ < 0) return out;
    char buffer[8192];
    while (true) {
        const ssize_t got = ::read(fd_, buffer, sizeof buffer);
        if (got <= 0) break;
        if (fifo_) {
            pending_.append(buffer, static_cast<std::size_t>(got));
            std::size_t newline;
            while ((newline = pending_.find('\n')) != std::string::npos) {
                const std::string line = pending_.substr(0, newline);
                pending_.erase(0, newline + 1);
                if (line.rfind("add ", 0) == 0) note({true, line.substr(4)}, out);
                else if (line.rfind("remove ", 0) == 0) note({false, line.substr(7)}, out);
            }
        } else {
            handle(std::string(buffer, static_cast<std::size_t>(got)), out);
        }
    }
    return out;
}
