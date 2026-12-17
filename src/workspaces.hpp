#pragma once

#include <string>

// The focused window, as the bar shows it.
struct WindowItem {
    std::string key;    // its address
    std::string appId;  // the window class, which names the app
    std::string title;
    int pid = 0;        // its process, which tells a Steam game apart

    bool operator==(const WindowItem&) const = default;
};

// A workspace as one monitor's bar shows it, independent of the compositor.
struct WorkspaceItem {
    std::string key;    // stable identity
    std::string label;  // short text shown on it
    long number = 0;    // 0 for named workspaces, which sort after numbered ones
    bool active = false;

    // Display order: numbered ascending, then named ones alphabetically.
    bool before(const WorkspaceItem& other) const {
        if ((number > 0) != (other.number > 0)) return number > 0;
        if (number != other.number) return number < other.number;
        return key < other.key;
    }

    bool operator==(const WorkspaceItem&) const = default;
};
