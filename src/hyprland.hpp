#pragma once

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "wm.hpp"
#include "workspaces.hpp"

// Talks to Hyprland over its two IPC sockets: one for requests, one that streams
// events. Understands the workspace format of both 0.56 and 0.57.
class Hyprland final : public WindowManager {
public:
    // nullptr when the shell is not running under Hyprland.
    static std::unique_ptr<Hyprland> connect();
    ~Hyprland() override;
    Hyprland(const Hyprland&) = delete;
    Hyprland& operator=(const Hyprland&) = delete;

    const char* name() const override { return "Hyprland"; }
    int eventFd() const override { return events_; }
    bool handleEvents() override;
    std::vector<WorkspaceItem> workspacesOn(const std::string& monitor) const override;
    void focusWorkspace(const std::string& key) const override;
    std::string focusedMonitor() const override;
    std::vector<Client> clients(bool detailed = false) const override;
    std::vector<Space> spaces() const override;
    std::vector<Screen> screens() const override;
    std::optional<std::pair<int, int>> cursor() const override;
    std::vector<Output> outputs() const override;
    void reloadConfig() const override;
    bool moveClient(const std::string& address, const std::string& selector) const override;
    bool closeClient(const std::string& address) const override;
    bool focusClient(const std::string& address) const override;
    std::optional<WindowItem> activeWindowOn(const std::string& monitor) const override;
    bool focusedFullscreen() const override { return state_.window && state_.window->fullscreen; }

private:
    struct Workspace {
        WorkspaceItem item;
        std::string name;
        std::string selector;  // how a dispatcher refers to it
        std::string monitor;
        int windows = 0;

        bool operator==(const Workspace&) const = default;
    };

    struct Monitor {
        std::string name;
        long id = -1;
        bool focused = false;
        std::string workspace;  // key of the one it shows

        bool operator==(const Monitor&) const = default;
    };

    // The focused window and the hints that say which monitor it is on.
    struct Window {
        WindowItem item;
        std::string monitorName;  // the hint may be a name,
        long monitorId = -1;      // or a number
        std::string workspace;    // or only its workspace
        bool fullscreen = false;  // really fullscreen, not just maximized

        bool operator==(const Window&) const = default;
    };

    struct State {
        std::vector<Workspace> workspaces;
        std::map<std::string, std::string> active;  // monitor name to workspace key
        std::vector<Monitor> monitors;
        std::optional<Window> window;

        bool operator==(const State&) const = default;
    };

    // What an event means for what is shown.
    enum class Change { None, Window, Everything };
    Change classify(std::string_view line) const;

    explicit Hyprland(std::string directory) : directory_(std::move(directory)) {}

    void openEvents();
    // Re-reads the focused window, and the workspaces too unless only the window
    // can have changed. True if it differs from before.
    bool refresh(bool everything = true);
    // Sends one request and returns the reply. Throws on failure.
    std::string request(const std::string& message) const;
    static void parse(State& state, const std::string& workspaces, const std::string& monitors);
    static std::optional<Window> parseWindow(const std::string& reply);

    std::string directory_;
    int events_ = -1;
    std::string pending_;  // an event line not yet complete
    State state_;
};
