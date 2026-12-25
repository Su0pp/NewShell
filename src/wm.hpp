#pragma once

#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "workspaces.hpp"

// What the shell asks of the compositor beyond plain Wayland: its workspaces and windows, and a few
// actions on them. Hyprland and niri each answer through their own IPC (hyprland.cpp, niri.cpp).
class WindowManager {
public:
    virtual ~WindowManager() = default;

    // The one the session runs, or nullptr under any other compositor.
    static std::unique_ptr<WindowManager> connect();

    // Its name, for the log and the few things that differ ("Hyprland", "niri").
    virtual const char* name() const = 0;

    // The event socket, to poll for reading. -1 once the connection is lost.
    virtual int eventFd() const = 0;
    // Call when eventFd() is readable. True if a workspace or the focused window changed.
    virtual bool handleEvents() = 0;

    // The workspaces to show on a monitor: those with windows, plus the current one even when it
    // is empty.
    virtual std::vector<WorkspaceItem> workspacesOn(const std::string& monitor) const = 0;
    virtual void focusWorkspace(const std::string& key) const = 0;
    // The monitor that has the keyboard focus; empty if unknown.
    virtual std::string focusedMonitor() const = 0;

    // Every open window, as the launcher lists them.
    struct Client {
        std::string address, title, appId, workspace;
        int pid = 0;
        // What the overview needs besides: where the window is (in the compositor's own
        // coordinates), on which monitor, and how recently it had the focus (0 is the
        // focused one).
        std::string monitor;
        int x = 0, y = 0, width = 0, height = 0;
        int focusOrder = 0;
        bool floating = false;
        bool placed = true;  // false when the window is not on screen and x, y mean nothing (niri)
    };
    // With `detailed` the monitor is looked up by name too.
    virtual std::vector<Client> clients(bool detailed = false) const = 0;

    // A workspace as the overview lists it.
    struct Space {
        std::string name;      // as a window says it is on it
        std::string selector;  // how an action refers to it
        std::string monitor;
        long number = 0;       // 0 for a named workspace
        int windows = 0;
        bool active = false;   // the one its monitor shows
        std::string title;     // how the overview names it, when not "Workspace <number>"
    };
    // Every workspace, read afresh, in display order.
    virtual std::vector<Space> spaces() const = 0;

    // A monitor with the size of the area it covers in the compositor's coordinates.
    struct Screen {
        std::string name;
        int x = 0, y = 0, width = 0, height = 0;
        bool focused = false;
    };
    virtual std::vector<Screen> screens() const = 0;
    // Where the mouse is among the monitors, when the compositor can be asked.
    virtual std::optional<std::pair<int, int>> cursor() const { return std::nullopt; }

    // How each monitor is set up right now, those that are off included; empty when only the Wayland
    // protocol says (niri keeps that right by itself).
    struct Output {
        std::string name;
        bool on = true;
        int width = 0, height = 0;  // of the mode
        int refresh = 0;            // in mHz
        int x = 0, y = 0, transform = 0;
        double scale = 1;
    };
    virtual std::vector<Output> outputs() const { return {}; }
    // Has the compositor read its config again now, when it can be asked to.
    virtual void reloadConfig() const {}

    // Whether the compositor has read its config again since the last call.
    bool takeReloaded() { return std::exchange(reloaded_, false); }

    // Whether windows came, went, moved or got the focus since the last call: whoever lists them asks again.
    bool takeWindowsChanged() { return std::exchange(windowsChanged_, false); }

    // Moves a window to a workspace without following it. False if the compositor refused.
    virtual bool moveClient(const std::string& address, const std::string& selector) const = 0;
    // Asks a window to close.
    virtual bool closeClient(const std::string& address) const = 0;
    // Gives a window the focus (and shows its workspace). False if the compositor refused.
    virtual bool focusClient(const std::string& address) const = 0;
    // The focused window, if it is on this monitor.
    virtual std::optional<WindowItem> activeWindowOn(const std::string& monitor) const = 0;
    // True while the focused window is fullscreen (a maximized one is not).
    virtual bool focusedFullscreen() const = 0;

protected:
    bool reloaded_ = false;
    bool windowsChanged_ = true;
};
