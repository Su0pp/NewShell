#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "art.hpp"
#include "icons.hpp"

// One notification an app has sent.
struct Notification {
    std::uint32_t id = 0;
    std::string app;      // what the app calls itself; the group it is listed under
    std::string summary;  // the title
    std::string body;     // plain text; markup is already stripped
    std::shared_ptr<const Image> icon;  // may be missing
    int urgency = 1;      // 0 low, 1 normal, 2 critical
    // Buttons the app offers, as (key, label). "default" is the click on the
    // notification itself and has no button.
    std::vector<std::pair<std::string, std::string>> actions;
    std::chrono::system_clock::time_point time;
    bool transient = false;  // shown as a toast only, never listed
    bool resident = false;   // stays listed after one of its actions is used

    bool hasDefault() const;
};

// The notification service (org.freedesktop.Notifications). It keeps the
// notifications that have not been dismissed, the ones that were (the history),
// which are showing as toasts, Do Not Disturb and the muted apps. Everything
// on the session bus is handled without blocking.
class Notifications {
public:
    // nullptr when there is no session bus, or when another notification daemon
    // (mako, dunst, ...) already owns the name; the reason goes to stderr.
    static std::unique_ptr<Notifications> connect();
    ~Notifications();
    Notifications(const Notifications&) = delete;
    Notifications& operator=(const Notifications&) = delete;

    // For the event loop, as for Tray.
    int fd() const;
    short events() const;
    int timeout() const;  // also wakes up for the next toast to go
    // Handles whatever has arrived and any toast that is due to go. True if
    // something shown may have changed.
    bool process();

    // Newest first.
    const std::deque<Notification>& list() const { return list_; }
    const std::deque<Notification>& history() const { return history_; }
    const Notification* find(std::uint32_t id) const;
    // The ids showing as toasts, newest first.
    std::vector<std::uint32_t> toasts() const;
    // Bumped by every change, so a user of the lists can tell.
    std::uint64_t revision() const { return revision_; }

    // Dismissing moves a notification to the history and tells its app.
    void dismiss(std::uint32_t id);
    void dismissApp(const std::string& app);
    void dismissAll();
    void clearHistory();
    // A notification from the shell itself. Its buttons come back through takeInvoked().
    std::uint32_t post(Notification note, int expireMs);
    // Takes one back: what it told about is over. It does not go to the history.
    void withdraw(std::uint32_t id) { close(id, 3, false); }
    std::vector<std::pair<std::uint32_t, std::string>> takeInvoked() { return std::exchange(invoked_, {}); }
    std::shared_ptr<const Image> iconNamed(const std::string& name);
    // Uses one of the app's actions, then dismisses unless the app keeps it.
    void invoke(std::uint32_t id, const std::string& key);
    // The toast goes; the notification stays listed.
    void hideToast(std::uint32_t id);
    void hideAllToasts();
    // While the pointer is on a toast, none of them goes away.
    void holdToasts(bool held);

    bool dnd() const { return dnd_; }
    // Game mode holds the toasts back (critical ones still show) without touching Do Not Disturb.
    // Ending the hold returns how many were kept in the list while it lasted.
    void hold(bool on);
    int endHold();
    void setDnd(bool on);
    bool muted(const std::string& app) const { return muted_.contains(app); }
    void setMuted(const std::string& app, bool muted);
    const std::set<std::string>& mutedApps() const { return muted_; }
    // Reads the muted apps from the file again (after a restore from a backup).
    void reloadMuted();

private:
    Notifications() = default;
    void setUp();
    void save() const;
    void load();
    void emitClosed(std::uint32_t id, std::uint32_t reason);
    void close(std::uint32_t id, std::uint32_t reason, bool toHistory);
    std::uint32_t add(Notification note, std::uint32_t replaces, int expireMs);
    void pruneTransient();

    static int onNotify(sd_bus_message* message, void* data, sd_bus_error* error);
    static int onClose(sd_bus_message* message, void* data, sd_bus_error* error);
    static int onCapabilities(sd_bus_message* message, void* data, sd_bus_error* error);
    static int onServerInformation(sd_bus_message* message, void* data, sd_bus_error* error);
    static const sd_bus_vtable vtable_[];

    struct Toast {
        std::uint32_t id;
        std::chrono::steady_clock::time_point until;
        bool sticky;
    };

    sd_bus* bus_ = nullptr;
    sd_bus_slot* object_ = nullptr;
    std::unique_ptr<Icons> icons_;
    std::unique_ptr<AppIcons> appIcons_;
    bool changed_ = false;
    bool held_ = false;
    std::chrono::steady_clock::time_point heldUntil_{};
    std::uint32_t nextId_ = 1;
    std::uint64_t revision_ = 0;

    std::deque<Notification> list_;
    std::deque<Notification> history_;
    std::vector<Toast> toasts_;  // newest first
    bool dnd_ = false;
    bool holding_ = false;
    int heldCount_ = 0;
    std::set<std::string> muted_;
    std::set<std::uint32_t> own_;  // posted by the shell
    std::vector<std::pair<std::uint32_t, std::string>> invoked_;
    std::string statePath_;
};
