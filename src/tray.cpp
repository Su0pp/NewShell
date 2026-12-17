#include "tray.hpp"

#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <format>
#include <stdexcept>
#include <string_view>
#include <utility>

#include "config.hpp"
#include "settings.hpp"
#include "dbus.hpp"

namespace {

using dbus::clipped;
using dbus::readDictionary;
using dbus::readVariant;
using dbus::Value;

constexpr const char* watcherName = "org.kde.StatusNotifierWatcher";
constexpr const char* watcherPath = "/StatusNotifierWatcher";
constexpr const char* itemInterface = "org.kde.StatusNotifierItem";
constexpr const char* itemPath = "/StatusNotifierItem";
constexpr const char* menuInterface = "com.canonical.dbusmenu";
// Limits on what apps can make the bar hold.
constexpr std::size_t itemLimit = 32;
constexpr int entryLimit = 400;  // in one menu, submenus included
constexpr int depthLimit = 6;
constexpr std::size_t iconCacheLimit = 128;
constexpr int wantedPixmap = 32;  // 2x scale

// Splits "name/path" as watchers list items; a bare name has the usual path.
std::pair<std::string, std::string> split(const std::string& listed) {
    const std::size_t slash = listed.find('/');
    if (slash == std::string::npos) return {listed, itemPath};
    return {listed.substr(0, slash), listed.substr(slash)};
}

// Reads a variant of exactly this type with `read`; skips any other.
template <typename Reader>
void readAs(sd_bus_message* message, const char* signature, Reader read) {
    char type = 0;
    const char* contents = nullptr;
    if (sd_bus_message_peek_type(message, &type, &contents) <= 0 || type != 'v' ||
        std::strcmp(contents, signature) != 0) {
        sd_bus_message_skip(message, "v");
        return;
    }
    if (sd_bus_message_enter_container(message, 'v', signature) < 0) return;
    read();
    sd_bus_message_exit_container(message);
}

// The most suitable of the sizes an app sends: the smallest that is large
// enough, else the largest.
std::shared_ptr<Image> readPixmaps(sd_bus_message* message) {
    const unsigned char* best = nullptr;
    std::size_t bestLength = 0;
    int bestWidth = 0, bestHeight = 0;
    readAs(message, "a(iiay)", [&] {
        if (sd_bus_message_enter_container(message, 'a', "(iiay)") < 0) return;
        while (sd_bus_message_enter_container(message, 'r', "iiay") > 0) {
            int width = 0, height = 0;
            const void* data = nullptr;
            std::size_t length = 0;
            if (sd_bus_message_read(message, "ii", &width, &height) < 0 ||
                sd_bus_message_read_array(message, 'y', &data, &length) < 0)
                return;
            const bool sound = width > 0 && height > 0 && width <= 1024 && height <= 1024 &&
                               length == static_cast<std::size_t>(width) * height * 4;
            const bool better = !best || (bestWidth < wantedPixmap
                                              ? width > bestWidth
                                              : width >= wantedPixmap && width < bestWidth);
            if (sound && better) {
                best = static_cast<const unsigned char*>(data);
                bestLength = length;
                bestWidth = width;
                bestHeight = height;
            }
            if (sd_bus_message_exit_container(message) < 0) return;
        }
        sd_bus_message_exit_container(message);
    });
    // The pointer stays good as long as the message does.
    return iconFromArgb(best, bestLength, bestWidth, bestHeight);
}

// Menu labels mark their keyboard shortcut with an underscore; two stand for a
// real one.
std::string menuText(const std::string& label) {
    std::string text;
    for (std::size_t i = 0; i < label.size(); ++i) {
        if (label[i] == '_') {
            if (i + 1 < label.size() && label[i + 1] == '_') text += label[++i];
            continue;
        }
        const bool space = label[i] == '\n' || label[i] == '\t' || label[i] == '\r';
        text += space ? ' ' : label[i];
    }
    return clipped(std::move(text), 200);
}

// Drops separators with nothing to separate.
void tidy(std::vector<TrayEntry>& entries) {
    std::vector<TrayEntry> kept;
    for (TrayEntry& entry : entries) {
        if (entry.separator && (kept.empty() || kept.back().separator)) continue;
        kept.push_back(std::move(entry));
    }
    if (!kept.empty() && kept.back().separator) kept.pop_back();
    entries = std::move(kept);
}

}  // namespace

struct Tray::Item {
    Tray* tray;
    std::string key;      // service and path together, as watchers list it
    std::string service;  // the bus name to call
    std::string path;
    std::string owner;    // the unique name signals come from

    bool loaded = false;
    std::string id, title, tooltip, status, menuPath, folder;
    bool itemIsMenu = false;
    bool noActivate = false;  // a left click turned out to do nothing
    bool menuMissing = false;  // it names a menu object that is not there
    Icon icon;

    TrayMenu menu;
    bool menuStale = true;
    bool watched = false;  // the menu was looked at since it last changed

    // Pending requests; releasing a slot cancels its reply.
    sd_bus_slot* ownerMatch = nullptr;
    sd_bus_slot* ownerCall = nullptr;
    sd_bus_slot* propertiesCall = nullptr;
    sd_bus_slot* activateCall = nullptr;
    sd_bus_slot* aboutCall = nullptr;
    sd_bus_slot* layoutCall = nullptr;
    bool stale = false;  // changed again while a request was under way

    // Forgets the menu, which is about to be a different one.
    void dropMenu() {
        layoutCall = sd_bus_slot_unref(layoutCall);
        aboutCall = sd_bus_slot_unref(aboutCall);
        menu = {};
        menuStale = true;
    }

    ~Item() {
        for (sd_bus_slot* slot :
             {ownerMatch, ownerCall, propertiesCall, activateCall, aboutCall, layoutCall})
            sd_bus_slot_unref(slot);
    }
};

const sd_bus_vtable Tray::watcherVtable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("RegisterStatusNotifierItem", "s", "", onRegisterItem,
                  SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("RegisterStatusNotifierHost", "s", "", onRegisterHost,
                  SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("RegisteredStatusNotifierItems", "as", onListItems, 0,
                    SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    // This bar is itself a host, so there always is one.
    SD_BUS_PROPERTY(
        "IsStatusNotifierHostRegistered", "b",
        [](sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*,
           sd_bus_error*) -> int { return sd_bus_message_append(reply, "b", 1); },
        0, 0),
    SD_BUS_PROPERTY(
        "ProtocolVersion", "i",
        [](sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*,
           sd_bus_error*) -> int { return sd_bus_message_append(reply, "i", 0); },
        0, 0),
    SD_BUS_SIGNAL("StatusNotifierItemRegistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierItemUnregistered", "s", 0),
    SD_BUS_SIGNAL("StatusNotifierHostRegistered", "", 0),
    SD_BUS_VTABLE_END};

std::unique_ptr<Tray> Tray::connect() {
    std::unique_ptr<Tray> tray(new Tray);
    try {
        tray->setUp();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "system tray unavailable: %s\n", error.what());
        return nullptr;
    }
    return tray;
}

void Tray::setUp() {
    const auto check = [](int result, const char* what) {
        if (result < 0)
            throw std::runtime_error(std::string(what) + ": " + std::strerror(-result));
    };
    icons_ = std::make_unique<Icons>(std::string(config::iconTheme));
    check(sd_bus_open_user(&bus_), "connecting to the session bus");
    // An app that does not answer is given up on after a few seconds.
    check(sd_bus_set_method_call_timeout(bus_, 5'000'000), "setting the timeout");
    const char* own = nullptr;
    check(sd_bus_get_unique_name(bus_, &own), "joining the session bus");
    ownName_ = own;
    hostName_ = std::format("org.kde.StatusNotifierHost-{}-1", getpid());

    sd_bus_slot* object = nullptr;
    check(sd_bus_add_object_vtable(bus_, &object, watcherPath, watcherName, watcherVtable, this),
          "offering the watcher");
    slots_.push_back(object);

    const auto match = [&](const char* rule, sd_bus_message_handler_t handler) {
        sd_bus_slot* slot = nullptr;
        check(sd_bus_add_match(bus_, &slot, rule, handler, this), "subscribing to signals");
        slots_.push_back(slot);
    };
    match("type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
          "member='NameOwnerChanged',arg0='org.kde.StatusNotifierWatcher'",
          onWatcherOwner);
    match("type='signal',interface='org.kde.StatusNotifierWatcher',"
          "path='/StatusNotifierWatcher'",
          onWatcherSignal);
    match("type='signal',interface='org.kde.StatusNotifierItem'", onItemSignal);
    match("type='signal',interface='org.freedesktop.DBus.Properties',"
          "member='PropertiesChanged',arg0='org.kde.StatusNotifierItem'",
          onItemSignal);
    match("type='signal',interface='com.canonical.dbusmenu'", onMenuSignal);

    check(sd_bus_request_name_async(bus_, nullptr, hostName_.c_str(), 0, onDone, this),
          "naming the tray");
    // Queued behind another bar's watcher, the name comes to us when that goes.
    check(sd_bus_request_name_async(bus_, nullptr, watcherName, SD_BUS_NAME_QUEUE,
                                    onNameRequested, this),
          "asking to be the watcher");
}

Tray::~Tray() {
    items_.clear();
    for (sd_bus_slot* slot : slots_) sd_bus_slot_unref(slot);
    sd_bus_flush_close_unref(bus_);
}

int Tray::fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }

short Tray::events() const {
    const int events = bus_ ? sd_bus_get_events(bus_) : 0;
    return events > 0 ? static_cast<short>(events) : 0;
}

int Tray::timeout() const { return dbus::timeout(bus_); }

bool Tray::process() {
    // Bounded, so an app that floods the bus cannot keep the bar from drawing;
    // what is left makes timeout() return 0.
    for (int turn = 0; bus_ && turn < 256; ++turn) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            std::fprintf(stderr, "system tray lost the session bus: %s\n",
                         std::strerror(-result));
            items_.clear();
            for (sd_bus_slot* slot : slots_) sd_bus_slot_unref(slot);
            slots_.clear();
            bus_ = sd_bus_close_unref(bus_);
            changed_ = true;
        }
    }
    return std::exchange(changed_, false);
}

TrayItem Tray::view(const Item& item) {
    const std::string& title = !item.title.empty()     ? item.title
                               : !item.tooltip.empty() ? item.tooltip
                                                       : item.id;
    const bool hasMenu = !item.menuPath.empty();
    return {item.key, title, item.icon, hasMenu,
            hasMenu && (item.itemIsMenu || item.noActivate)};
}

std::vector<TrayItem> Tray::items() const {
    std::vector<TrayItem> shown;
    for (const auto& item : items_) {
        if (!item->loaded) continue;
        if (item->status == "Passive" && !Settings::get().showPassiveTrayItems()) continue;
        shown.push_back(view(*item));
    }
    return shown;
}

Tray::Item* Tray::find(const std::string& key) const {
    const auto found =
        std::ranges::find_if(items_, [&](const auto& item) { return item->key == key; });
    return found == items_.end() ? nullptr : found->get();
}

void Tray::announce(const char* signal, const std::string& key) {
    if (role_ != Role::Watcher) return;
    sd_bus_emit_signal(bus_, watcherPath, watcherName, signal, "s", key.c_str());
    sd_bus_emit_properties_changed(bus_, watcherPath, watcherName,
                                   "RegisteredStatusNotifierItems", nullptr);
}

void Tray::add(const std::string& service, const std::string& path) {
    if (!sd_bus_service_name_is_valid(service.c_str()) ||
        !sd_bus_object_path_is_valid(path.c_str()))
        return;
    const std::string key = service + path;
    if (Item* known = find(key)) {
        fetch(*known);  // registered again: perhaps it changed
        return;
    }
    if (items_.size() >= itemLimit) {
        std::fprintf(stderr, "system tray is full, ignoring %.100s\n", key.c_str());
        return;
    }
    auto item = std::make_unique<Item>();
    item->tray = this;
    item->key = key;
    item->service = service;
    item->path = path;
    // Watched before asking who it is, so its leaving cannot be missed. A valid
    // bus name has no quotes to escape.
    const std::string rule = std::format(
        "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
        "member='NameOwnerChanged',arg0='{}'",
        service);
    sd_bus_add_match_async(bus_, &item->ownerMatch, rule.c_str(), onItemOwnerChanged, nullptr,
                           item.get());
    sd_bus_call_method_async(bus_, &item->ownerCall, dbus::busName, dbus::busPath, dbus::busName,
                             "GetNameOwner", onItemOwner, item.get(), "s", service.c_str());
    items_.push_back(std::move(item));
    announce("StatusNotifierItemRegistered", key);
}

void Tray::remove(const std::string& key) {
    const auto found =
        std::ranges::find_if(items_, [&](const auto& item) { return item->key == key; });
    if (found == items_.end()) return;
    const std::string gone = (*found)->key;  // `key` may belong to the item
    items_.erase(found);
    changed_ = true;
    announce("StatusNotifierItemUnregistered", gone);
}

void Tray::fetch(Item& item) {
    if (item.owner.empty()) return;  // fetched once the owner is known
    if (item.propertiesCall) {
        item.stale = true;  // ask again once this one is answered
        return;
    }
    sd_bus_call_method_async(bus_, &item.propertiesCall, item.service.c_str(), item.path.c_str(),
                             dbus::properties, "GetAll", onProperties, &item, "s", itemInterface);
}

// ---- Being the watcher, or a host of another one ----------------------------

void Tray::becomeWatcher() {
    if (role_ == Role::Watcher) return;
    role_ = Role::Watcher;
    sd_bus_emit_signal(bus_, watcherPath, watcherName, "StatusNotifierHostRegistered", "");
    sd_bus_emit_properties_changed(bus_, watcherPath, watcherName,
                                   "RegisteredStatusNotifierItems", nullptr);
}

void Tray::becomeHost() {
    role_ = Role::Host;
    sd_bus_call_method_async(bus_, nullptr, watcherName, watcherPath, watcherName,
                             "RegisterStatusNotifierHost", onDone, this, "s", hostName_.c_str());
    sd_bus_call_method_async(bus_, nullptr, watcherName, watcherPath, dbus::properties, "Get",
                             onWatcherItems, this, "ss", watcherName,
                             "RegisteredStatusNotifierItems");
}

int Tray::onNameRequested(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& tray = *static_cast<Tray*>(data);
    std::uint32_t result = 0;
    if (const sd_bus_error* error = sd_bus_message_get_error(reply)) {
        std::fprintf(stderr, "system tray: %s\n", error->message ? error->message : error->name);
    } else if (sd_bus_message_read(reply, "u", &result) >= 0) {
        // The bus answers 1 for "yours", 2 for "queued" and 4 for "already yours".
        if (result == 1 || result == 4) tray.becomeWatcher();
        if (result == 2) tray.becomeHost();
    }
    return 0;
}

int Tray::onWatcherOwner(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& tray = *static_cast<Tray*>(data);
    const char *name = nullptr, *before = nullptr, *after = nullptr;
    if (sd_bus_message_read(signal, "sss", &name, &before, &after) < 0) return 0;
    if (tray.ownName_ == after) {
        tray.becomeWatcher();
    } else if (*after) {
        tray.becomeHost();
    }
    return 0;
}

int Tray::onWatcherItems(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& tray = *static_cast<Tray*>(data);
    if (sd_bus_message_is_method_error(reply, nullptr)) return 0;
    readAs(reply, "as", [&] {
        if (sd_bus_message_enter_container(reply, 'a', "s") < 0) return;
        const char* listed = nullptr;
        while (sd_bus_message_read_basic(reply, 's', &listed) > 0) {
            const auto [service, path] = split(listed);
            tray.add(service, path);
        }
        sd_bus_message_exit_container(reply);
    });
    return 0;
}

// Another watcher telling of items that came or went.
int Tray::onWatcherSignal(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& tray = *static_cast<Tray*>(data);
    const char* sender = sd_bus_message_get_sender(signal);
    if (tray.role_ != Role::Host || !sender || tray.ownName_ == sender) return 0;
    const std::string_view member = sd_bus_message_get_member(signal);
    const bool registered = member == "StatusNotifierItemRegistered";
    if (!registered && member != "StatusNotifierItemUnregistered") return 0;
    const char* listed = nullptr;
    if (sd_bus_message_read(signal, "s", &listed) < 0) return 0;
    const auto [service, path] = split(listed);
    if (registered) {
        tray.add(service, path);
    } else {
        tray.remove(service + path);
    }
    return 0;
}

int Tray::onRegisterItem(sd_bus_message* call, void* data, sd_bus_error* error) {
    auto& tray = *static_cast<Tray*>(data);
    const char* argument = nullptr;
    if (const int result = sd_bus_message_read(call, "s", &argument); result < 0) return result;
    const char* sender = sd_bus_message_get_sender(call);
    if (!sender) return -EINVAL;
    // Apps give their bus name, or the path of the item on their connection.
    const auto [service, path] = *argument == '/'
                                     ? std::pair<std::string, std::string>(sender, argument)
                                     : split(argument);
    if (!sd_bus_service_name_is_valid(service.c_str()) ||
        !sd_bus_object_path_is_valid(path.c_str())) {
        return sd_bus_error_set(error, SD_BUS_ERROR_INVALID_ARGS,
                                "not a bus name or an object path");
    }
    const int result = sd_bus_reply_method_return(call, "");
    tray.add(service, path);
    return result;
}

int Tray::onRegisterHost(sd_bus_message* call, void* data, sd_bus_error*) {
    auto& tray = *static_cast<Tray*>(data);
    const int result = sd_bus_reply_method_return(call, "");
    sd_bus_emit_signal(tray.bus_, watcherPath, watcherName, "StatusNotifierHostRegistered", "");
    return result;
}

int Tray::onListItems(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply,
                      void* data, sd_bus_error*) {
    const auto& tray = *static_cast<Tray*>(data);
    int result = sd_bus_message_open_container(reply, 'a', "s");
    for (const auto& item : tray.items_) {
        if (result >= 0) result = sd_bus_message_append(reply, "s", item->key.c_str());
    }
    return result < 0 ? result : sd_bus_message_close_container(reply);
}

// ---- Items ------------------------------------------------------------------

int Tray::onItemOwner(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& item = *static_cast<Item*>(data);
    Tray& tray = *item.tray;
    item.ownerCall = sd_bus_slot_unref(item.ownerCall);
    const char* owner = nullptr;
    if (sd_bus_message_is_method_error(reply, nullptr) ||
        sd_bus_message_read(reply, "s", &owner) < 0) {
        tray.remove(item.key);  // already gone
        return 0;
    }
    // The same item listed under two names of one app is shown once.
    const bool twice = std::ranges::any_of(tray.items_, [&](const auto& other) {
        return other.get() != &item && other->owner == owner && other->path == item.path;
    });
    if (twice) {
        tray.remove(item.key);
        return 0;
    }
    item.owner = owner;
    tray.fetch(item);
    return 0;
}

int Tray::onItemOwnerChanged(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& item = *static_cast<Item*>(data);
    Tray& tray = *item.tray;
    const char *name = nullptr, *before = nullptr, *after = nullptr;
    if (sd_bus_message_read(signal, "sss", &name, &before, &after) < 0) return 0;
    if (!*after) {
        tray.remove(item.key);
        return 0;
    }
    // Another process holds the name now.
    item.owner = after;
    item.noActivate = false;
    item.dropMenu();
    item.propertiesCall = sd_bus_slot_unref(item.propertiesCall);
    tray.fetch(item);
    return 0;
}

std::vector<Tray::Item*> Tray::sentBy(sd_bus_message* signal) const {
    std::vector<Item*> found;
    const char* sender = sd_bus_message_get_sender(signal);
    for (const auto& item : items_) {
        if (sender && item->owner == sender) found.push_back(item.get());
    }
    return found;
}

int Tray::onItemSignal(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& tray = *static_cast<Tray*>(data);
    const char* path = sd_bus_message_get_path(signal);
    for (Item* item : tray.sentBy(signal)) {
        if (path && item->path == path) tray.fetch(*item);
    }
    return 0;
}

int Tray::onProperties(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& item = *static_cast<Item*>(data);
    Tray& tray = *item.tray;
    item.propertiesCall = sd_bus_slot_unref(item.propertiesCall);

    if (const sd_bus_error* error = sd_bus_message_get_error(reply)) {
        std::fprintf(stderr, "tray item %.100s: %s\n", item.key.c_str(),
                     error->message ? error->message : error->name);
    } else {
        const bool wasShown = item.loaded && item.status != "Passive";
        const TrayItem before = view(item);
        // Anything missing from the reply goes back to its default.
        std::string id, title, tooltip, status, menuPath, folder;
        std::string iconName, attentionName, overlayName;
        std::shared_ptr<Image> pixmap, attentionPixmap, overlayPixmap;
        bool itemIsMenu = false;

        const bool ok = readDictionary(reply, [&](std::string_view key) {
            if (key == "IconPixmap") {
                pixmap = readPixmaps(reply);
            } else if (key == "AttentionIconPixmap") {
                attentionPixmap = readPixmaps(reply);
            } else if (key == "OverlayIconPixmap") {
                overlayPixmap = readPixmaps(reply);
            } else if (key == "ToolTip") {
                readAs(reply, "(sa(iiay)ss)", [&] {
                    if (sd_bus_message_enter_container(reply, 'r', "sa(iiay)ss") < 0) return;
                    const char *icon = nullptr, *heading = nullptr;
                    if (sd_bus_message_read(reply, "s", &icon) >= 0 &&
                        sd_bus_message_skip(reply, "a(iiay)") >= 0 &&
                        sd_bus_message_read(reply, "s", &heading) >= 0) {
                        tooltip = menuText(heading);
                        sd_bus_message_skip(reply, "s");
                    }
                    sd_bus_message_exit_container(reply);
                });
            } else {
                const Value value = readVariant(reply);
                if (key == "Id") id = clipped(value.text, 200);
                if (key == "Title") title = clipped(value.text, 200);
                if (key == "Status") status = value.text;
                if (key == "IconName") iconName = value.text;
                if (key == "AttentionIconName") attentionName = value.text;
                if (key == "OverlayIconName") overlayName = value.text;
                if (key == "IconThemePath") folder = value.text;
                if (key == "Menu") menuPath = value.text;
                if (key == "ItemIsMenu") itemIsMenu = value.number != 0;
            }
        });

        if (ok) {
            // Some say they have no menu with a path of its own.
            if (menuPath == "/" || menuPath == "/NO_DBUSMENU" || item.menuMissing ||
                !sd_bus_object_path_is_valid(menuPath.c_str()))
                menuPath.clear();
            if (menuPath != item.menuPath) item.dropMenu();
            item.loaded = true;
            item.id = id;
            item.title = title;
            item.tooltip = tooltip;
            item.status = status;
            item.menuPath = menuPath;
            item.folder = folder;
            item.itemIsMenu = itemIsMenu;

            // A named icon comes before pixels sent along.
            const auto choose = [&](const std::string& name, std::shared_ptr<Image> pixels) {
                auto image = tray.icons_->named(name, folder);
                return image ? image : pixels;
            };
            const bool attention = status == "NeedsAttention";
            std::shared_ptr<Image> icon;
            if (attention) icon = choose(attentionName, attentionPixmap);
            const bool ownAttention = icon != nullptr;
            if (!icon) icon = choose(iconName, pixmap);
            if (icon) {
                if (const auto overlay = choose(overlayName, overlayPixmap))
                    addOverlay(*icon, *overlay);
                if (attention && !ownAttention) addDot(*icon, theme::error);
            }
            // The same picture again keeps its identity, so nothing redraws.
            if (!icon || !item.icon || icon->size != item.icon->size ||
                icon->pixels != item.icon->pixels)
                item.icon = std::move(icon);

            if (view(item) != before || wasShown != (status != "Passive")) tray.changed_ = true;
        }
    }

    if (std::exchange(item.stale, false)) tray.fetch(item);
    return 0;
}

// ---- Actions ----------------------------------------------------------------

void Tray::activate(const std::string& key) {
    Item* item = find(key);
    if (!item) return;
    // Where on the screen the click was is not something a Wayland bar knows.
    item->activateCall = sd_bus_slot_unref(item->activateCall);
    sd_bus_call_method_async(bus_, &item->activateCall, item->service.c_str(), item->path.c_str(),
                             itemInterface, "Activate", onActivated, item, "ii", 0, 0);
}

int Tray::onActivated(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& item = *static_cast<Item*>(data);
    item.activateCall = sd_bus_slot_unref(item.activateCall);
    const sd_bus_error* error = sd_bus_message_get_error(reply);
    if (!error) return 0;
    // Apps built on libappindicator only have a menu.
    const std::string_view name = error->name;
    if (name == SD_BUS_ERROR_UNKNOWN_METHOD || name == SD_BUS_ERROR_NOT_SUPPORTED ||
        name == SD_BUS_ERROR_UNKNOWN_INTERFACE) {
        item.noActivate = true;
        item.tray->changed_ = true;
    } else {
        std::fprintf(stderr, "tray item %.100s: %s\n", item.key.c_str(),
                     error->message ? error->message : error->name);
    }
    return 0;
}

void Tray::secondaryActivate(const std::string& key) {
    const Item* item = find(key);
    if (!item) return;
    sd_bus_call_method_async(bus_, nullptr, item->service.c_str(), item->path.c_str(),
                             itemInterface, "SecondaryActivate", onDone, this, "ii", 0, 0);
}

void Tray::scroll(const std::string& key, int notches) {
    const Item* item = find(key);
    if (!item) return;
    // As far as Qt counts one wheel notch.
    sd_bus_call_method_async(bus_, nullptr, item->service.c_str(), item->path.c_str(),
                             itemInterface, "Scroll", onDone, this, "is", notches * 120,
                             "vertical");
}

void Tray::contextMenu(const std::string& key) {
    const Item* item = find(key);
    if (!item) return;
    sd_bus_call_method_async(bus_, nullptr, item->service.c_str(), item->path.c_str(),
                             itemInterface, "ContextMenu", onDone, this, "ii", 0, 0);
}

int Tray::onDone(sd_bus_message* reply, void*, sd_bus_error*) {
    const sd_bus_error* error = sd_bus_message_get_error(reply);
    // Not every app offers every action; that is no news.
    if (error && std::string_view(error->name) != SD_BUS_ERROR_UNKNOWN_METHOD &&
        std::string_view(error->name) != SD_BUS_ERROR_UNKNOWN_OBJECT) {
        std::fprintf(stderr, "system tray: %s\n", error->message ? error->message : error->name);
    }
    return 0;
}

// ---- Menus ------------------------------------------------------------------

void Tray::menuEvent(Item& item, int entry, const char* event) {
    sd_bus_call_method_async(bus_, nullptr, item.service.c_str(), item.menuPath.c_str(),
                             menuInterface, "Event", onDone, this, "isvu", entry, event, "i", 0,
                             std::uint32_t{0});
}

void Tray::openMenu(const std::string& key, int entry) {
    Item* item = find(key);
    if (!item || item->menuPath.empty()) return;
    // Some apps fill their menus only when told they are about to be seen.
    item->aboutCall = sd_bus_slot_unref(item->aboutCall);
    sd_bus_call_method_async(bus_, &item->aboutCall, item->service.c_str(),
                             item->menuPath.c_str(), menuInterface, "AboutToShow", onAboutToShow,
                             item, "i", entry);
    menuEvent(*item, entry, "opened");
    item->menuStale = true;
    changed_ = true;
}

void Tray::closeMenu(const std::string& key, int entry) {
    Item* item = find(key);
    if (!item || item->menuPath.empty()) return;
    menuEvent(*item, entry, "closed");
}

int Tray::onAboutToShow(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& item = *static_cast<Item*>(data);
    item.aboutCall = sd_bus_slot_unref(item.aboutCall);
    int update = 0;
    if (!sd_bus_message_is_method_error(reply, nullptr) &&
        sd_bus_message_read(reply, "b", &update) >= 0 && update) {
        item.menuStale = true;
        item.tray->changed_ = true;
    }
    return 0;
}

const TrayMenu* Tray::menu(const std::string& key) {
    Item* item = find(key);
    if (!item || item->menuPath.empty()) return nullptr;
    item->watched = true;
    if (item->menuStale && !item->layoutCall) fetchMenu(*item);
    return &item->menu;
}

void Tray::fetchMenu(Item& item) {
    item.menuStale = false;
    // The whole tree, with every property.
    sd_bus_call_method_async(bus_, &item.layoutCall, item.service.c_str(), item.menuPath.c_str(),
                             menuInterface, "GetLayout", onLayout, &item, "iias", 0, -1, 0);
}

void Tray::choose(const std::string& key, int entry) {
    Item* item = find(key);
    if (!item || item->menuPath.empty()) return;
    menuEvent(*item, entry, "clicked");
    item->menuStale = true;
}

int Tray::onMenuSignal(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& tray = *static_cast<Tray*>(data);
    const std::string_view member = sd_bus_message_get_member(signal);
    if (member != "LayoutUpdated" && member != "ItemsPropertiesUpdated") return 0;
    const char* path = sd_bus_message_get_path(signal);
    for (Item* item : tray.sentBy(signal)) {
        if (!path || item->menuPath != path) continue;
        item->menuStale = true;
        // A bar showing it asks again while redrawing.
        if (std::exchange(item->watched, false)) tray.changed_ = true;
    }
    return 0;
}

Tray::Icon Tray::menuIcon(const std::string& name, const std::string& data,
                          const std::string& folder) {
    if (name.empty() && data.empty()) return nullptr;
    const std::string key = name.empty() ? "data:" + data : "name:" + folder + '\n' + name;
    if (const auto known = menuIcons_.find(key); known != menuIcons_.end()) return known->second;
    Icon icon;
    if (!name.empty()) icon = icons_->named(name, folder);
    if (!icon && !data.empty()) icon = iconFromBytes({data.begin(), data.end()});
    if (menuIcons_.size() >= iconCacheLimit) menuIcons_.clear();
    menuIcons_[key] = icon;
    return icon;
}

// One (ia{sv}av): an id, its properties and its children.
bool Tray::readEntry(sd_bus_message* message, const Item& item, TrayEntry& entry, bool& visible,
                     int depth, int& budget) {
    if (sd_bus_message_enter_container(message, 'r', "ia{sv}av") < 0 ||
        sd_bus_message_read(message, "i", &entry.id) < 0)
        return false;
    visible = true;
    std::string iconName, iconData, toggle;
    int state = 0;
    const bool ok = readDictionary(message, [&](std::string_view key) {
        if (key == "icon-data") {
            readAs(message, "ay", [&] {
                const void* bytes = nullptr;
                std::size_t length = 0;
                if (sd_bus_message_read_array(message, 'y', &bytes, &length) >= 0 &&
                    length <= 256 * 1024)
                    iconData.assign(static_cast<const char*>(bytes), length);
            });
            return;
        }
        const Value value = readVariant(message);
        if (key == "label") entry.label = menuText(value.text);
        if (key == "enabled" && value.isNumber) entry.enabled = value.number != 0;
        if (key == "visible" && value.isNumber) visible = value.number != 0;
        if (key == "type") entry.separator = value.text == "separator";
        if (key == "toggle-type") toggle = value.text;
        if (key == "toggle-state") state = static_cast<int>(value.number);
        if (key == "children-display") entry.submenu = value.text == "submenu";
        if (key == "icon-name") iconName = value.text;
    });
    if (!ok) return false;
    if (toggle == "checkmark") entry.mark = TrayEntry::Mark::Check;
    if (toggle == "radio") entry.mark = TrayEntry::Mark::Radio;
    entry.checked = state == 1;
    if (visible) entry.icon = menuIcon(iconName, iconData, item.folder);

    if (sd_bus_message_enter_container(message, 'a', "v") < 0) return false;
    while (true) {
        char type = 0;
        const char* contents = nullptr;
        const int more = sd_bus_message_peek_type(message, &type, &contents);
        if (more < 0) return false;
        if (more == 0) break;
        if (type != 'v' || std::strcmp(contents, "(ia{sv}av)") != 0 || depth >= depthLimit ||
            budget <= 0) {
            if (sd_bus_message_skip(message, "v") < 0) return false;
            continue;
        }
        --budget;
        TrayEntry child;
        bool shown = true;
        if (sd_bus_message_enter_container(message, 'v', "(ia{sv}av)") < 0 ||
            !readEntry(message, item, child, shown, depth + 1, budget) ||
            sd_bus_message_exit_container(message) < 0)
            return false;
        if (shown) entry.children.push_back(std::move(child));
    }
    tidy(entry.children);
    return sd_bus_message_exit_container(message) >= 0 &&
           sd_bus_message_exit_container(message) >= 0;
}

int Tray::onLayout(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& item = *static_cast<Item*>(data);
    Tray& tray = *item.tray;
    item.layoutCall = sd_bus_slot_unref(item.layoutCall);
    std::uint32_t revision = 0;
    TrayEntry root;
    bool visible = true;
    int budget = entryLimit;
    if (const sd_bus_error* error = sd_bus_message_get_error(reply)) {
        const std::string_view name = error->name ? error->name : "";
        if (name == SD_BUS_ERROR_UNKNOWN_OBJECT || name == SD_BUS_ERROR_UNKNOWN_METHOD ||
            name == SD_BUS_ERROR_UNKNOWN_INTERFACE) {
            // The app names a menu it does not offer (some do, with "/MenuBar"): treat it as
            // having none, so a click asks the app to show its own.
            item.menuMissing = true;
            item.menuPath.clear();
        } else {
            std::fprintf(stderr, "tray menu of %.100s: %s\n", item.key.c_str(),
                         error->message ? error->message : error->name);
        }
    } else if (sd_bus_message_read(reply, "u", &revision) >= 0 &&
               tray.readEntry(reply, item, root, visible, 0, budget)) {
        item.menu.root = std::move(root);
    }
    item.menu.loaded = true;
    tray.changed_ = true;
    return 0;
}
