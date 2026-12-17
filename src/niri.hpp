#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>

#include "wm.hpp"

// Talks to niri over $NIRI_SOCKET: one connection that streams events (and so keeps the state of
// the workspaces, the windows and the focus up to date), and a fresh one for every request or action,
// each a line of JSON answered by a line of JSON.
//
// niri's workspaces are a column per monitor that always ends in an empty one, numbered from 1 on
// each monitor; a window's place is a column in a strip that scrolls, so a window off screen has no
// position.
class Niri final : public WindowManager {
public:
    // nullptr when the shell is not running under niri.
    static std::unique_ptr<Niri> connect();
    ~Niri() override;
    Niri(const Niri&) = delete;
    Niri& operator=(const Niri&) = delete;

    const char* name() const override { return "niri"; }
    int eventFd() const override { return events_; }
    bool handleEvents() override;
    std::vector<WorkspaceItem> workspacesOn(const std::string& monitor) const override;
    void focusWorkspace(const std::string& key) const override;
    std::string focusedMonitor() const override;
    std::vector<Client> clients(bool detailed = false) const override;
    std::vector<Space> spaces() const override;
    std::vector<Screen> screens() const override;
    bool moveClient(const std::string& address, const std::string& selector) const override;
    bool closeClient(const std::string& address) const override;
    bool focusClient(const std::string& address) const override;
    std::optional<WindowItem> activeWindowOn(const std::string& monitor) const override;
    bool focusedFullscreen() const override;

private:
    struct Workspace {
        std::uint64_t id = 0;
        int index = 0;  // from 1 on its monitor
        std::string name, output;
        bool active = false, focused = false;
    };
    struct Window {
        std::uint64_t id = 0;
        std::string title, appId;
        int pid = 0;
        std::optional<std::uint64_t> workspace;
        bool focused = false, floating = false;
        int width = 0, height = 0;  // the window itself, in logical pixels
        std::optional<std::pair<double, double>> tile;  // where its tile is in the workspace's view
        double offsetX = 0, offsetY = 0;                // and the window within the tile
        double focusedAt = 0;                           // seconds on the monotonic clock; 0 if never
    };
    struct Output {
        std::string name;
        int x = 0, y = 0, width = 0, height = 0;  // logical
    };

    explicit Niri(std::string socket) : socket_(std::move(socket)) {}

    // One request or action, as JSON; the reply's "Ok" part, or nullopt on any failure.
    std::optional<std::string> request(const std::string& message) const;
    bool action(const std::string& json) const;
    // Applies one event line; true if what the bar shows may have changed.
    bool apply(const std::string& line);
    void readOutputs();
    const Workspace* workspace(std::optional<std::uint64_t> id) const;
    const Window* focusedWindow() const;

    std::string socket_;
    int events_ = -1;
    std::string pending_;
    std::map<std::uint64_t, Workspace> workspaces_;
    std::map<std::uint64_t, Window> windows_;
    std::map<std::string, Output> outputs_;
};
