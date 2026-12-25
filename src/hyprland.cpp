#include "hyprland.hpp"

#include <sys/socket.h>
#include <sys/time.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string_view>
#include <system_error>
#include <utility>

#include "dbus.hpp"

namespace {

using Json = nlohmann::json;

// Events after which the workspaces may look different. Others, such as window
// title changes, arrive often and are ignored.
constexpr std::array<std::string_view, 17> relevantEvents = {
    "workspace",         "focusedmon",      "createworkspace", "destroyworkspace",
    "moveworkspace",     "renameworkspace", "changeworkspaceid", "openwindow",
    "closewindow",       "movewindow",      "activespecial",   "monitoradded",
    "monitorremoved",    "configreloaded",  "pin",             "moveintogroup",
    "moveoutofgroup"};

// The name of an event without a "v2" ending.
std::string_view eventName(std::string_view line) {
    std::string_view name = line.substr(0, line.find(">>"));
    if (name.ends_with("v2")) name.remove_suffix(2);
    return name;
}

// What follows the ">>".
std::string_view eventData(std::string_view line) {
    const std::size_t at = line.find(">>");
    return at == std::string_view::npos ? std::string_view{} : line.substr(at + 2);
}

// Addresses come with and without the 0x in front.
std::string_view bare(std::string_view address) {
    return address.starts_with("0x") ? address.substr(2) : address;
}

// Closes a file descriptor when it goes out of scope.
struct Socket {
    int fd = -1;
    ~Socket() {
        if (fd >= 0) close(fd);
    }
    int release() { return std::exchange(fd, -1); }
};

[[noreturn]] void fail(const std::string& what) {
    throw std::system_error(errno, std::generic_category(), what);
}

int connectTo(const std::string& path) {
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path)
        throw std::runtime_error("socket path is too long: " + path);
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);

    Socket socket{::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)};
    if (socket.fd < 0) fail("socket");
    // A request must never freeze the bar for long.
    const timeval timeout{.tv_sec = 1, .tv_usec = 0};
    setsockopt(socket.fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof timeout);
    setsockopt(socket.fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);
    if (::connect(socket.fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) != 0)
        fail("connecting to " + path);
    return socket.release();
}

// Hyprland 0.57 identifies workspaces by "address", 0.56 by "id".
std::string keyOf(const Json& workspace) {
    if (workspace.contains("address")) return workspace.at("address").get<std::string>();
    return std::to_string(workspace.at("id").get<long>());
}

// Long names do not fit on a workspace, so they show their first character.
std::string shortLabel(const std::string& name) {
    const auto continues = [](char c) { return (static_cast<unsigned char>(c) & 0xc0) == 0x80; };
    const auto characters = std::ranges::count_if(name, [&](char c) { return !continues(c); });
    if (characters <= 2) return name;
    std::size_t end = 1;
    while (end < name.size() && continues(name[end])) ++end;
    return name.substr(0, end);
}

// The key of a workspace object that may lack both fields.
std::string optionalKey(const Json& workspace) {
    if (!workspace.is_object()) return "";
    if (workspace.contains("address") && workspace.at("address").is_string())
        return workspace.at("address").get<std::string>();
    if (workspace.contains("id") && workspace.at("id").is_number_integer())
        return std::to_string(workspace.at("id").get<long>());
    return "";
}

// Quotes a string for use inside Lua code.
std::string luaString(const std::string& text) {
    std::string quoted = "\"";
    for (const char c : text) {
        if (c == '"' || c == '\\') quoted += '\\';
        if (static_cast<unsigned char>(c) >= 0x20) quoted += c;
    }
    return quoted + '"';
}

}  // namespace

std::unique_ptr<Hyprland> Hyprland::connect() {
    const char* runtime = std::getenv("XDG_RUNTIME_DIR");
    const char* instance = std::getenv("HYPRLAND_INSTANCE_SIGNATURE");
    if (!runtime || !instance) return nullptr;

    std::unique_ptr<Hyprland> hyprland(
        new Hyprland(std::format("{}/hypr/{}", runtime, instance)));
    try {
        // Listen first, so nothing that happens during the first query is missed.
        hyprland->openEvents();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Hyprland IPC unavailable: %s\n", error.what());
        return nullptr;
    }
    hyprland->refresh();
    return hyprland;
}

Hyprland::~Hyprland() {
    if (events_ >= 0) close(events_);
}

void Hyprland::openEvents() { events_ = connectTo(directory_ + "/.socket2.sock"); }

Hyprland::Change Hyprland::classify(std::string_view line) const {
    const std::string_view name = eventName(line);
    if (std::ranges::find(relevantEvents, name) != relevantEvents.end())
        return Change::Everything;
    if (name == "activewindow" || name == "fullscreen") return Change::Window;
    // Titles change all the time; only the focused window's matters.
    if (name == "windowtitle" && state_.window) {
        std::string_view data = eventData(line);
        data = data.substr(0, data.find(','));
        if (bare(data) == bare(state_.window->item.key)) return Change::Window;
    }
    return Change::None;
}

bool Hyprland::handleEvents() {
    Change change = Change::None;
    bool closed = false;
    char buffer[4096];
    // Take everything that is waiting, then query once.
    while (true) {
        const ssize_t size = recv(events_, buffer, sizeof buffer, MSG_DONTWAIT);
        if (size > 0) {
            pending_.append(buffer, static_cast<std::size_t>(size));
            std::size_t end;
            while ((end = pending_.find('\n')) != std::string::npos) {
                const std::string_view event = std::string_view(pending_).substr(0, end);
                if (event.starts_with("configreloaded")) reloaded_ = true;
                const Change now = classify(event);
                if (now != Change::None) windowsChanged_ = true;
                change = std::max(change, now);
                pending_.erase(0, end + 1);
            }
        } else if (size < 0 && errno == EINTR) {
            continue;
        } else {
            closed = size == 0 || (errno != EAGAIN && errno != EWOULDBLOCK);
            break;
        }
    }

    if (closed) {
        // Hyprland drops listeners that fall far behind, so try once more.
        close(events_);
        events_ = -1;
        pending_.clear();
        try {
            openEvents();
            change = Change::Everything;
            windowsChanged_ = true;
            std::fprintf(stderr, "reconnected to Hyprland events\n");
        } catch (const std::exception& error) {
            std::fprintf(stderr, "lost Hyprland events: %s\n", error.what());
        }
    }

    return change != Change::None && refresh(change == Change::Everything);
}

bool Hyprland::refresh(bool everything) {
    State next = state_;
    if (everything) {
        try {
            // Two statements: argument evaluation order would otherwise be unspecified.
            const std::string workspaces = request("j/workspaces");
            parse(next, workspaces, request("j/monitors"));
        } catch (const std::exception& error) {
            std::fprintf(stderr, "could not read Hyprland workspaces: %s\n", error.what());
            next = state_;  // keep showing what we had
        }
    }
    try {
        next.window = parseWindow(request("j/activewindow"));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not read the Hyprland window: %s\n", error.what());
    }
    if (next == state_) return false;
    state_ = std::move(next);
    return true;
}

std::string Hyprland::request(const std::string& message) const {
    const Socket socket{connectTo(directory_ + "/.socket.sock")};

    std::size_t sent = 0;
    while (sent < message.size()) {
        const ssize_t size =
            send(socket.fd, message.data() + sent, message.size() - sent, MSG_NOSIGNAL);
        if (size < 0 && errno == EINTR) continue;
        if (size <= 0) fail("sending to Hyprland");
        sent += static_cast<std::size_t>(size);
    }

    // Hyprland closes the connection after the reply.
    std::string reply;
    char buffer[4096];
    while (true) {
        const ssize_t size = recv(socket.fd, buffer, sizeof buffer, 0);
        if (size == 0) return reply;
        if (size < 0 && errno == EINTR) continue;
        if (size < 0) fail("reading from Hyprland");
        reply.append(buffer, static_cast<std::size_t>(size));
    }
}

void Hyprland::parse(State& state, const std::string& workspaces, const std::string& monitors) {
    state.workspaces.clear();
    state.active.clear();
    state.monitors.clear();

    for (const Json& entry : Json::parse(workspaces)) {
        const std::string name = entry.at("name").get<std::string>();
        // Special workspaces (scratchpads) are not part of the row.
        if (entry.value("type", "") == "special" || name.starts_with("special")) continue;

        Workspace workspace;
        workspace.item.key = keyOf(entry);
        workspace.item.label = shortLabel(name);
        workspace.name = name;
        // Named workspaces have no id in 0.57 and a negative one in 0.56.
        const long id = entry.value("id", 0L);
        if (id > 0) {
            workspace.item.number = id;
            workspace.selector = std::to_string(id);
        } else {
            const std::string address = entry.value("address", name);
            workspace.selector = luaString("name:" + address);
        }
        workspace.monitor = entry.at("monitor").get<std::string>();
        workspace.windows = entry.at("windows").get<int>();
        state.workspaces.push_back(std::move(workspace));
    }
    // Hyprland's own order is arbitrary and would defeat the change detection.
    std::ranges::sort(state.workspaces, [](const Workspace& a, const Workspace& b) {
        return a.item.before(b.item);
    });

    for (const Json& monitor : Json::parse(monitors)) {
        Monitor entry;
        entry.name = monitor.at("name").get<std::string>();
        entry.id = monitor.value("id", -1L);
        entry.focused = monitor.value("focused", false);
        entry.workspace = keyOf(monitor.at("activeWorkspace"));
        state.active[entry.name] = entry.workspace;
        state.monitors.push_back(std::move(entry));
    }
}

// The focused window; "{}" or nothing at all when there is none.
std::optional<Hyprland::Window> Hyprland::parseWindow(const std::string& reply) {
    const Json json = Json::parse(reply, nullptr, false);
    if (!json.is_object() || !json.contains("address") || !json.at("address").is_string())
        return std::nullopt;

    // Text fields that hold something else are taken as empty.
    const auto field = [&](const char* name) {
        return json.contains(name) && json.at(name).is_string() ? json.at(name).get<std::string>()
                                                                : std::string{};
    };
    Window window;
    window.item.key = json.at("address").get<std::string>();
    window.item.appId = field("class");
    window.item.title = dbus::clipped(field("title"), 200);
    if (json.contains("pid") && json.at("pid").is_number_integer()) window.item.pid = json.at("pid").get<int>();
    // A window with neither is one that is not really there.
    if (window.item.appId.empty() && window.item.title.empty()) return std::nullopt;
    if (json.contains("monitor")) {
        const Json& monitor = json.at("monitor");
        if (monitor.is_string()) window.monitorName = monitor.get<std::string>();
        if (monitor.is_number_integer()) window.monitorId = monitor.get<long>();
    }
    if (json.contains("workspace")) window.workspace = optionalKey(json.at("workspace"));
    // Older versions say true or false; newer ones a mode: 1 is maximized, 2 and 3 fullscreen.
    if (json.contains("fullscreen")) {
        const Json& mode = json.at("fullscreen");
        if (mode.is_boolean()) window.fullscreen = mode.get<bool>();
        else if (mode.is_number_integer()) window.fullscreen = mode.get<int>() >= 2;
    }
    return window;
}

std::vector<WorkspaceItem> Hyprland::workspacesOn(const std::string& monitor) const {
    const auto found = state_.active.find(monitor);
    const std::string active = found == state_.active.end() ? "" : found->second;

    std::vector<WorkspaceItem> items;
    for (const Workspace& workspace : state_.workspaces) {
        if (workspace.monitor != monitor) continue;
        const bool current = workspace.item.key == active;
        if (!current && workspace.windows == 0) continue;
        items.push_back(workspace.item);
        items.back().active = current;
    }
    return items;
}

void Hyprland::focusWorkspace(const std::string& key) const {
    const auto found = std::ranges::find_if(
        state_.workspaces, [&](const Workspace& w) { return w.item.key == key; });
    if (found == state_.workspaces.end()) return;

    try {
        // Dispatchers are Lua with a Lua config.
        const std::string reply = request(
            std::format("/dispatch hl.dsp.focus({{ workspace = {} }})", found->selector));
        if (!reply.starts_with("ok"))
            std::fprintf(stderr, "Hyprland did not switch workspace: %s\n", reply.c_str());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not switch workspace: %s\n", error.what());
    }
}

std::optional<WindowItem> Hyprland::activeWindowOn(const std::string& monitor) const {
    if (!state_.window) return std::nullopt;
    const Window& window = *state_.window;

    // Whichever way the window says where it is, then the focused monitor.
    const auto by = [&](auto&& matches) {
        return std::ranges::find_if(state_.monitors, matches);
    };
    auto found = state_.monitors.end();
    if (!window.monitorName.empty()) {
        found = by([&](const Monitor& m) { return m.name == window.monitorName; });
    } else if (window.monitorId >= 0) {
        found = by([&](const Monitor& m) { return m.id == window.monitorId; });
    }
    if (found == state_.monitors.end() && !window.workspace.empty())
        found = by([&](const Monitor& m) { return m.workspace == window.workspace; });
    if (found == state_.monitors.end()) found = by([](const Monitor& m) { return m.focused; });
    if (found == state_.monitors.end() || found->name != monitor) return std::nullopt;
    return window.item;
}

std::vector<WindowManager::Client> Hyprland::clients(bool detailed) const {
    std::vector<Client> list;
    try {
        std::map<long, std::string> monitorNames;
        if (detailed) {
            for (const Json& monitor : Json::parse(request("j/monitors"))) {
                if (monitor.contains("name") && monitor.at("name").is_string())
                    monitorNames[monitor.value("id", -1L)] = monitor.at("name").get<std::string>();
            }
        }
        for (const Json& entry : Json::parse(request("j/clients"))) {
            if (!entry.value("mapped", true)) continue;
            Client client;
            client.address = entry.value("address", "");
            client.appId = entry.value("class", "");
            if (entry.contains("pid") && entry.at("pid").is_number_integer()) client.pid = entry.at("pid").get<int>();
            client.title = dbus::clipped(entry.value("title", ""), 200);
            if (entry.contains("workspace")) {
                const Json& workspace = entry.at("workspace");
                if (workspace.is_object()) client.workspace = workspace.value("name", "");
            }
            if (client.address.empty() || (client.appId.empty() && client.title.empty())) continue;
            if (detailed) {
                if (entry.contains("monitor") && entry.at("monitor").is_number_integer())
                    client.monitor = monitorNames[entry.at("monitor").get<long>()];
                const auto pair = [&](const char* name, int& a, int& b) {
                    if (!entry.contains(name) || !entry.at(name).is_array() || entry.at(name).size() < 2) return;
                    const Json& values = entry.at(name);
                    if (values[0].is_number()) a = static_cast<int>(values[0].get<double>());
                    if (values[1].is_number()) b = static_cast<int>(values[1].get<double>());
                };
                pair("at", client.x, client.y);
                pair("size", client.width, client.height);
                client.focusOrder = entry.value("focusHistoryID", 1000);
                client.floating = entry.value("floating", false);
            }
            list.push_back(std::move(client));
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not list the windows: %s\n", error.what());
    }
    return list;
}

std::vector<WindowManager::Space> Hyprland::spaces() const {
    std::vector<Space> list;
    try {
        State fresh;
        parse(fresh, request("j/workspaces"), request("j/monitors"));
        for (const Workspace& workspace : fresh.workspaces) {
            Space space;
            space.name = workspace.name;
            space.selector = workspace.selector;
            space.monitor = workspace.monitor;
            space.number = workspace.item.number;
            space.windows = workspace.windows;
            const auto active = fresh.active.find(workspace.monitor);
            space.active = active != fresh.active.end() && active->second == workspace.item.key;
            list.push_back(std::move(space));
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not list the workspaces: %s\n", error.what());
    }
    return list;
}

std::vector<WindowManager::Output> Hyprland::outputs() const {
    std::vector<Output> list;
    try {
        for (const Json& monitor : Json::parse(request("j/monitors all"))) {
            if (!monitor.contains("name") || !monitor.at("name").is_string()) continue;
            Output output;
            output.name = monitor.at("name").get<std::string>();
            output.on = !monitor.value("disabled", false);
            output.width = monitor.value("width", 0);
            output.height = monitor.value("height", 0);
            output.refresh = static_cast<int>(std::lround(monitor.value("refreshRate", 0.0) * 1000));
            output.x = monitor.value("x", 0);
            output.y = monitor.value("y", 0);
            output.transform = std::clamp(monitor.value("transform", 0), 0, 7);
            output.scale = monitor.value("scale", 1.0);
            if (output.scale < 0.1) output.scale = 1;
            list.push_back(std::move(output));
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "displays: could not list the monitors: %s\n", error.what());
        return {};
    }
    return list;
}

void Hyprland::reloadConfig() const {
    try {
        request("/reload");
    } catch (const std::exception& error) {
        std::fprintf(stderr, "displays: could not have the config read: %s\n", error.what());
    }
}

std::optional<std::pair<int, int>> Hyprland::cursor() const {
    const Json at = Json::parse(request("j/cursorpos"), nullptr, false);
    if (!at.is_object() || !at.contains("x") || !at.contains("y") || !at.at("x").is_number() || !at.at("y").is_number()) return std::nullopt;
    return std::pair{static_cast<int>(at.at("x").get<double>()), static_cast<int>(at.at("y").get<double>())};
}

std::vector<WindowManager::Screen> Hyprland::screens() const {
    std::vector<Screen> list;
    try {
        for (const Json& monitor : Json::parse(request("j/monitors"))) {
            if (!monitor.contains("name") || !monitor.at("name").is_string()) continue;
            Screen screen;
            screen.name = monitor.at("name").get<std::string>();
            screen.x = monitor.value("x", 0);
            screen.y = monitor.value("y", 0);
            double width = monitor.value("width", 0), height = monitor.value("height", 0);
            const double scale = monitor.value("scale", 1.0);
            if (scale > 0.1) {
                width /= scale;
                height /= scale;
            }
            // Turned a quarter: the compositor's width is the picture's height.
            if (monitor.value("transform", 0) % 2 == 1) std::swap(width, height);
            screen.width = static_cast<int>(std::lround(width));
            screen.height = static_cast<int>(std::lround(height));
            screen.focused = monitor.value("focused", false);
            if (screen.width > 0 && screen.height > 0) list.push_back(std::move(screen));
        }
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not list the monitors: %s\n", error.what());
    }
    return list;
}

namespace {
bool validAddress(const std::string& address) {
    // An address is hex digits after "0x"; nothing else goes into the request.
    return address.size() >= 3 && address.starts_with("0x") &&
           address.find_first_not_of("0123456789abcdef", 2) == std::string::npos;
}
}  // namespace

bool Hyprland::moveClient(const std::string& address, const std::string& selector) const {
    if (!validAddress(address) || selector.empty()) return false;
    try {
        const std::string reply = request(std::format(
            "/dispatch hl.dsp.window.move({{ workspace = {}, follow = false, window = \"address:{}\" }})", selector, address));
        if (reply.starts_with("ok")) return true;
        std::fprintf(stderr, "Hyprland did not move the window: %s\n", reply.c_str());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not move the window: %s\n", error.what());
    }
    return false;
}

bool Hyprland::closeClient(const std::string& address) const {
    if (!validAddress(address)) return false;
    try {
        const std::string reply =
            request(std::format("/dispatch hl.dsp.window.close({{ window = \"address:{}\" }})", address));
        if (reply.starts_with("ok")) return true;
        std::fprintf(stderr, "Hyprland did not close the window: %s\n", reply.c_str());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not close the window: %s\n", error.what());
    }
    return false;
}

bool Hyprland::focusClient(const std::string& address) const {
    // An address is hex digits after "0x"; nothing else goes into the request.
    if (address.size() < 3 || !address.starts_with("0x") ||
        address.find_first_not_of("0123456789abcdef", 2) != std::string::npos)
        return false;
    try {
        // Dispatchers are Lua with a Lua config.
        const std::string reply = request(std::format("/dispatch hl.dsp.focus({{ window = \"address:{}\" }})", address));
        if (reply.starts_with("ok")) return true;
        std::fprintf(stderr, "Hyprland did not focus the window: %s\n", reply.c_str());
    } catch (const std::exception& error) {
        std::fprintf(stderr, "could not focus the window: %s\n", error.what());
    }
    return false;
}

std::string Hyprland::focusedMonitor() const {
    for (const Monitor& monitor : state_.monitors) {
        if (monitor.focused) return monitor.name;
    }
    return {};
}

