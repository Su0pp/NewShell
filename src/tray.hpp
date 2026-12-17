#pragma once

#include <systemd/sd-bus.h>

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "art.hpp"
#include "icons.hpp"

// One app's icon in the tray.
struct TrayItem {
    std::string key;    // unique, and stable while the app keeps it
    std::string title;  // what the app calls itself
    std::shared_ptr<const Image> icon;  // may be missing
    bool hasMenu = false;
    bool menuOnly = false;  // a left click should open the menu

    bool operator==(const TrayItem&) const = default;
};

// A line of an app's menu, or a submenu holding more of them.
struct TrayEntry {
    enum class Mark { None, Check, Radio };

    int id = 0;
    std::string label;
    std::shared_ptr<const Image> icon;
    Mark mark = Mark::None;
    bool checked = false;
    bool enabled = true;
    bool separator = false;
    bool submenu = false;
    std::vector<TrayEntry> children;
};

struct TrayMenu {
    bool loaded = false;  // the app has answered at least once
    TrayEntry root;       // its children are the menu
};

// The system tray: StatusNotifierItem icons and their menus (com.canonical.
// dbusmenu). It serves as the watcher apps register with, unless another bar
// already does, in which case it shows that watcher's items and takes over when
// it goes. Everything is asynchronous, so an app that hangs cannot freeze the
// bar.
class Tray {
public:
    // nullptr when there is no session bus.
    static std::unique_ptr<Tray> connect();
    ~Tray();
    Tray(const Tray&) = delete;
    Tray& operator=(const Tray&) = delete;

    // For the event loop, as for Media.
    int fd() const;
    short events() const;
    int timeout() const;
    // Handles whatever has arrived. True if something shown may have changed.
    bool process();

    // The items to show, oldest first.
    std::vector<TrayItem> items() const;

    // A left click, a middle click and the wheel (positive is upwards).
    void activate(const std::string& key);
    void secondaryActivate(const std::string& key);
    void scroll(const std::string& key, int notches);
    // Asks an app without a menu we can draw to show its own.
    void contextMenu(const std::string& key);

    // Tell the app its menu, or a submenu of it, is being opened or closed.
    void openMenu(const std::string& key, int entry = 0);
    void closeMenu(const std::string& key, int entry = 0);
    // The menu as last heard, fetching it if that is out of date. nullptr if the
    // item has none. Valid until the next call to process().
    const TrayMenu* menu(const std::string& key);
    // Chooses a menu entry.
    void choose(const std::string& key, int entry);

private:
    struct Item;
    using Icon = std::shared_ptr<const Image>;
    enum class Role { Waiting, Watcher, Host };

    Tray() = default;

    void setUp();
    // Items are named as the watcher lists them: bus name and object path.
    void add(const std::string& service, const std::string& path);
    void remove(const std::string& key);
    Item* find(const std::string& key) const;
    // The item a signal comes from.
    std::vector<Item*> sentBy(sd_bus_message* signal) const;
    void fetch(Item& item);
    void fetchMenu(Item& item);
    static TrayItem view(const Item& item);
    bool readEntry(sd_bus_message* message, const Item& item, TrayEntry& entry, bool& visible,
                   int depth, int& budget);
    Icon menuIcon(const std::string& name, const std::string& data, const std::string& folder);
    void announce(const char* signal, const std::string& key);
    void menuEvent(Item& item, int entry, const char* event);
    void becomeWatcher();
    void becomeHost();

    static int onNameRequested(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onWatcherOwner(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onWatcherItems(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onWatcherSignal(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onRegisterItem(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onRegisterHost(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onListItems(sd_bus* bus, const char* path, const char* interface,
                           const char* property, sd_bus_message* reply, void* data,
                           sd_bus_error* error);
    static int onItemSignal(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onMenuSignal(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onItemOwnerChanged(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onItemOwner(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onProperties(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onActivated(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onAboutToShow(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onLayout(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onDone(sd_bus_message* reply, void* data, sd_bus_error* error);

    static const sd_bus_vtable watcherVtable[];

    sd_bus* bus_ = nullptr;
    std::vector<sd_bus_slot*> slots_;  // the watcher object and signal matches
    std::string ownName_;              // our unique name on the bus
    std::string hostName_;
    Role role_ = Role::Waiting;
    std::vector<std::unique_ptr<Item>> items_;  // oldest first
    std::unique_ptr<Icons> icons_;
    std::map<std::string, Icon> menuIcons_;  // by name or bytes
    bool changed_ = false;
};
