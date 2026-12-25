#include "niri.hpp"

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <nlohmann/json.hpp>

using Json = nlohmann::json;

namespace {

int connectTo(const std::string& path) {
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0) return -1;
    sockaddr_un address{};
    address.sun_family = AF_UNIX;
    if (path.size() >= sizeof address.sun_path) {
        close(fd);
        return -1;
    }
    std::memcpy(address.sun_path, path.c_str(), path.size() + 1);
    if (::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) < 0) {
        close(fd);
        return -1;
    }
    return fd;
}

bool writeAll(int fd, const std::string& text) {
    std::size_t done = 0;
    while (done < text.size()) {
        const ssize_t n = write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return false;
        done += static_cast<std::size_t>(n);
    }
    return true;
}

std::string text(const Json& json, const char* key) {
    const auto it = json.find(key);
    return it != json.end() && it->is_string() ? it->get<std::string>() : std::string{};
}

std::optional<std::uint64_t> id(const Json& json, const char* key) {
    const auto it = json.find(key);
    if (it == json.end() || !it->is_number_unsigned()) {
        if (it != json.end() && it->is_number_integer() && it->get<long long>() >= 0)
            return static_cast<std::uint64_t>(it->get<long long>());
        return std::nullopt;
    }
    return it->get<std::uint64_t>();
}

bool flag(const Json& json, const char* key) {
    const auto it = json.find(key);
    return it != json.end() && it->is_boolean() && it->get<bool>();
}

// A pair such as [1280, 720], or nullopt for null or anything else.
std::optional<std::pair<double, double>> pair(const Json& json, const char* key) {
    const auto it = json.find(key);
    if (it == json.end() || !it->is_array() || it->size() != 2 || !(*it)[0].is_number() || !(*it)[1].is_number())
        return std::nullopt;
    return std::pair{(*it)[0].get<double>(), (*it)[1].get<double>()};
}

}  // namespace

std::unique_ptr<Niri> Niri::connect() {
    const char* socket = std::getenv("NIRI_SOCKET");
    if (!socket || !*socket) return nullptr;
    std::unique_ptr<Niri> niri(new Niri(socket));
    // Listen first, so nothing that happens while the state is read is missed. The stream starts
    // with the whole state anyway.
    niri->events_ = connectTo(niri->socket_);
    if (niri->events_ < 0 || !writeAll(niri->events_, "\"EventStream\"\n")) {
        std::fprintf(stderr, "niri IPC unavailable at %s\n", socket);
        if (niri->events_ >= 0) close(niri->events_);
        return nullptr;
    }
    fcntl(niri->events_, F_SETFL, fcntl(niri->events_, F_GETFL) | O_NONBLOCK);
    niri->readOutputs();
    if (const auto reply = niri->request("\"Workspaces\"")) niri->apply("{\"WorkspacesChanged\":{\"workspaces\":" + *reply + "}}");
    if (const auto reply = niri->request("\"Windows\"")) niri->apply("{\"WindowsChanged\":{\"windows\":" + *reply + "}}");
    return niri;
}

Niri::~Niri() {
    if (events_ >= 0) close(events_);
}

std::optional<std::string> Niri::request(const std::string& message) const {
    const int fd = connectTo(socket_);
    if (fd < 0) return std::nullopt;
    std::string reply;
    bool ok = writeAll(fd, message + "\n");
    if (ok) shutdown(fd, SHUT_WR);
    char buffer[8192];
    while (ok && reply.find('\n') == std::string::npos) {
        pollfd waiting{fd, POLLIN, 0};
        if (poll(&waiting, 1, 1500) <= 0) break;
        const ssize_t n = read(fd, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) break;
        reply.append(buffer, static_cast<std::size_t>(n));
    }
    close(fd);
    const Json json = Json::parse(reply.substr(0, reply.find('\n')), nullptr, false);
    if (json.is_discarded() || !json.is_object() || !json.contains("Ok")) {
        if (!json.is_discarded() && json.is_object() && json.contains("Err"))
            std::fprintf(stderr, "niri: %s: %s\n", message.c_str(), json.at("Err").dump().c_str());
        return std::nullopt;
    }
    const Json& answer = json.at("Ok");
    // {"Workspaces": [...]} gives the list; "Handled" stays as it is.
    if (answer.is_object() && answer.size() == 1) return answer.front().dump();
    return answer.dump();
}

bool Niri::action(const std::string& json) const {
    return request("{\"Action\":" + json + "}").has_value();
}

void Niri::readOutputs() {
    const auto reply = request("\"Outputs\"");
    if (!reply) return;
    const Json json = Json::parse(*reply, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return;
    outputs_.clear();
    for (const auto& [name, output] : json.items()) {
        if (!output.is_object() || !output.contains("logical") || !output.at("logical").is_object()) continue;
        const Json& logical = output.at("logical");
        Output out;
        out.name = name;
        out.x = logical.value("x", 0);
        out.y = logical.value("y", 0);
        out.width = logical.value("width", 0);
        out.height = logical.value("height", 0);
        outputs_[name] = out;
    }
}

namespace {

void readWindow(const Json& json, auto& window) {
    window.id = id(json, "id").value_or(0);
    window.title = text(json, "title");
    window.appId = text(json, "app_id");
    window.pid = json.contains("pid") && json.at("pid").is_number_integer() ? json.at("pid").get<int>() : 0;
    window.workspace = id(json, "workspace_id");
    window.focused = flag(json, "is_focused");
    window.floating = flag(json, "is_floating");
    if (json.contains("layout") && json.at("layout").is_object()) {
        const Json& layout = json.at("layout");
        if (const auto size = pair(layout, "window_size")) {
            window.width = static_cast<int>(std::lround(size->first));
            window.height = static_cast<int>(std::lround(size->second));
        }
        window.tile = pair(layout, "tile_pos_in_workspace_view");
        if (const auto offset = pair(layout, "window_offset_in_tile")) {
            window.offsetX = offset->first;
            window.offsetY = offset->second;
        }
    }
    if (json.contains("focus_timestamp") && json.at("focus_timestamp").is_object()) {
        const Json& at = json.at("focus_timestamp");
        window.focusedAt = at.value("secs", 0.0) + at.value("nanos", 0.0) / 1e9;
    }
}

}  // namespace

bool Niri::apply(const std::string& line) {
    const Json json = Json::parse(line, nullptr, false);
    if (json.is_discarded() || !json.is_object() || json.size() != 1) return false;
    const std::string event = json.begin().key();
    const Json body = json.begin().value();
    if (event == "ConfigLoaded") reloaded_ = true;
    if (!body.is_object()) return false;  // {"Ok": "Handled"}, the stream's first line

    if (event == "WorkspacesChanged" && body.contains("workspaces") && body.at("workspaces").is_array()) {
        workspaces_.clear();
        for (const Json& item : body.at("workspaces")) {
            if (!item.is_object()) continue;
            Workspace space;
            space.id = id(item, "id").value_or(0);
            space.index = item.value("idx", 0);
            space.name = text(item, "name");
            space.output = text(item, "output");
            space.active = flag(item, "is_active");
            space.focused = flag(item, "is_focused");
            workspaces_[space.id] = space;
        }
        // Monitors come and go with their workspaces; niri sends no event of their own.
        readOutputs();
        return true;
    }
    if (event == "WorkspaceActivated") {
        const auto which = id(body, "id");
        const auto found = which ? workspaces_.find(*which) : workspaces_.end();
        if (found == workspaces_.end()) return false;
        const bool focused = flag(body, "focused");
        for (auto& [key, space] : workspaces_) {
            if (space.output == found->second.output) space.active = key == *which;
            if (focused) space.focused = key == *which;
        }
        return true;
    }
    if (event == "WindowsChanged" && body.contains("windows") && body.at("windows").is_array()) {
        windows_.clear();
        for (const Json& item : body.at("windows")) {
            if (!item.is_object()) continue;
            Window window;
            readWindow(item, window);
            windows_[window.id] = window;
        }
        return true;
    }
    if (event == "WindowOpenedOrChanged" && body.contains("window") && body.at("window").is_object()) {
        Window window;
        readWindow(body.at("window"), window);
        if (window.focused)
            for (auto& [key, other] : windows_) other.focused = false;
        windows_[window.id] = window;
        return true;
    }
    if (event == "WindowClosed") {
        if (const auto which = id(body, "id")) return windows_.erase(*which) > 0;
        return false;
    }
    if (event == "WindowFocusChanged") {
        const auto which = id(body, "id");
        for (auto& [key, window] : windows_) window.focused = which && key == *which;
        return true;
    }
    if (event == "WindowFocusTimestampChanged") {
        const auto which = id(body, "id");
        const auto found = which ? windows_.find(*which) : windows_.end();
        if (found != windows_.end() && body.contains("focus_timestamp") && body.at("focus_timestamp").is_object()) {
            const Json& at = body.at("focus_timestamp");
            found->second.focusedAt = at.value("secs", 0.0) + at.value("nanos", 0.0) / 1e9;
        }
        return false;
    }
    if (event == "WindowLayoutsChanged" && body.contains("changes") && body.at("changes").is_array()) {
        bool focusedMoved = false;
        for (const Json& change : body.at("changes")) {
            if (!change.is_array() || change.size() != 2 || !change[0].is_number() || !change[1].is_object()) continue;
            const auto found = windows_.find(change[0].get<std::uint64_t>());
            if (found == windows_.end()) continue;
            Window updated = found->second;
            const Json& layout = change[1];
            if (const auto size = pair(layout, "window_size")) {
                updated.width = static_cast<int>(std::lround(size->first));
                updated.height = static_cast<int>(std::lround(size->second));
            }
            updated.tile = pair(layout, "tile_pos_in_workspace_view");
            if (const auto offset = pair(layout, "window_offset_in_tile")) {
                updated.offsetX = offset->first;
                updated.offsetY = offset->second;
            }
            focusedMoved |= updated.focused && (updated.width != found->second.width || updated.height != found->second.height);
            found->second = updated;
        }
        // Only a size change of the focused window matters (it may have gone fullscreen).
        return focusedMoved;
    }
    return false;
}

bool Niri::handleEvents() {
    char buffer[16384];
    bool changed = false;
    for (;;) {
        const ssize_t n = read(events_, buffer, sizeof buffer);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        if (n <= 0) {
            // niri is gone (it restarted, or the session is ending).
            std::fprintf(stderr, "niri: the event stream closed\n");
            close(events_);
            events_ = -1;
            workspaces_.clear();
            windows_.clear();
            windowsChanged_ = true;
            return true;
        }
        pending_.append(buffer, static_cast<std::size_t>(n));
        std::size_t start = 0;
        for (std::size_t end; (end = pending_.find('\n', start)) != std::string::npos; start = end + 1)
            if (apply(pending_.substr(start, end - start))) changed = windowsChanged_ = true;
        pending_.erase(0, start);
        pollfd more{events_, POLLIN, 0};
        if (poll(&more, 1, 0) <= 0) break;
    }
    return changed;
}

const Niri::Workspace* Niri::workspace(std::optional<std::uint64_t> which) const {
    if (!which) return nullptr;
    const auto found = workspaces_.find(*which);
    return found == workspaces_.end() ? nullptr : &found->second;
}

const Niri::Window* Niri::focusedWindow() const {
    for (const auto& [key, window] : windows_)
        if (window.focused) return &window;
    return nullptr;
}

std::vector<WorkspaceItem> Niri::workspacesOn(const std::string& monitor) const {
    std::vector<WorkspaceItem> items;
    for (const auto& [key, space] : workspaces_) {
        if (space.output != monitor) continue;
        const bool used = std::ranges::any_of(windows_, [&](const auto& w) { return w.second.workspace == key; });
        if (!used && !space.active) continue;
        // niri's own order (its index) is kept, named or not.
        items.push_back({std::to_string(key), space.name.empty() ? std::to_string(space.index) : space.name,
                         space.index, space.active});
    }
    std::ranges::sort(items, [](const WorkspaceItem& a, const WorkspaceItem& b) { return a.number < b.number; });
    return items;
}

void Niri::focusWorkspace(const std::string& key) const {
    action(std::format("{{\"FocusWorkspace\":{{\"reference\":{{\"Id\":{}}}}}}}", std::strtoull(key.c_str(), nullptr, 10)));
}

std::string Niri::focusedMonitor() const {
    for (const auto& [key, space] : workspaces_)
        if (space.focused) return space.output;
    return {};
}

std::vector<WindowManager::Client> Niri::clients(bool) const {
    std::vector<const Window*> order;
    for (const auto& [key, window] : windows_) order.push_back(&window);
    // Most recently focused first, the focused one before all.
    std::ranges::stable_sort(order, [](const Window* a, const Window* b) {
        if (a->focused != b->focused) return a->focused;
        return a->focusedAt > b->focusedAt;
    });
    std::vector<Client> clients;
    int rank = 0;
    for (const Window* window : order) {
        Client client;
        client.address = std::to_string(window->id);
        client.title = window->title;
        client.appId = window->appId;
        client.pid = window->pid;
        client.workspace = window->workspace ? std::to_string(*window->workspace) : "";
        const Workspace* space = workspace(window->workspace);
        client.monitor = space ? space->output : "";
        client.width = window->width;
        client.height = window->height;
        client.floating = window->floating;
        client.focusOrder = rank++;
        const auto output = outputs_.find(client.monitor);
        client.placed = window->tile.has_value() && output != outputs_.end() && space && space->active;
        if (client.placed) {
            client.x = output->second.x + static_cast<int>(std::lround(window->tile->first + window->offsetX));
            client.y = output->second.y + static_cast<int>(std::lround(window->tile->second + window->offsetY));
        }
        clients.push_back(std::move(client));
    }
    return clients;
}

std::vector<WindowManager::Space> Niri::spaces() const {
    std::vector<Space> spaces;
    for (const auto& [key, space] : workspaces_) {
        Space out;
        out.name = std::to_string(key);
        out.selector = out.name;
        out.monitor = space.output;
        out.number = space.index;
        out.active = space.active;
        // Numbers start again on each monitor, so with more than one the monitor is said too.
        out.title = space.name.empty() ? std::format("Workspace {}", space.index) : space.name;
        if (outputs_.size() > 1 && !space.output.empty()) out.title += " \u00b7 " + space.output;
        out.windows = static_cast<int>(std::ranges::count_if(windows_, [&](const auto& w) { return w.second.workspace == key; }));
        spaces.push_back(std::move(out));
    }
    std::ranges::sort(spaces, [](const Space& a, const Space& b) {
        if (a.monitor != b.monitor) return a.monitor < b.monitor;
        return a.number < b.number;
    });
    return spaces;
}

std::vector<WindowManager::Screen> Niri::screens() const {
    const std::string focused = focusedMonitor();
    std::vector<Screen> screens;
    for (const auto& [name, output] : outputs_)
        screens.push_back({name, output.x, output.y, output.width, output.height, name == focused});
    return screens;
}

bool Niri::moveClient(const std::string& address, const std::string& selector) const {
    return action(std::format("{{\"MoveWindowToWorkspace\":{{\"window_id\":{},\"reference\":{{\"Id\":{}}},\"focus\":false}}}}",
                              std::strtoull(address.c_str(), nullptr, 10), std::strtoull(selector.c_str(), nullptr, 10)));
}

bool Niri::closeClient(const std::string& address) const {
    return action(std::format("{{\"CloseWindow\":{{\"id\":{}}}}}", std::strtoull(address.c_str(), nullptr, 10)));
}

bool Niri::focusClient(const std::string& address) const {
    return action(std::format("{{\"FocusWindow\":{{\"id\":{}}}}}", std::strtoull(address.c_str(), nullptr, 10)));
}

std::optional<WindowItem> Niri::activeWindowOn(const std::string& monitor) const {
    const Window* window = focusedWindow();
    if (!window) return std::nullopt;
    const Workspace* space = workspace(window->workspace);
    if (!space || space->output != monitor) return std::nullopt;
    return WindowItem{std::to_string(window->id), window->appId, window->title, window->pid};
}

// niri does not say whether a window is fullscreen; a fullscreen one is exactly as large as its
// monitor (a maximized column keeps the gaps and leaves room for the bar).
bool Niri::focusedFullscreen() const {
    const Window* window = focusedWindow();
    if (!window) return false;
    const Workspace* space = workspace(window->workspace);
    if (!space) return false;
    const auto output = outputs_.find(space->output);
    if (output == outputs_.end()) return false;
    return std::abs(window->width - output->second.width) <= 1 && std::abs(window->height - output->second.height) <= 1;
}
