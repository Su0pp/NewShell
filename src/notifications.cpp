#include "notifications.hpp"

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <stdexcept>

#include "config.hpp"
#include "settings.hpp"
#include "dbus.hpp"

namespace {

using dbus::clipped;
using namespace std::chrono_literals;

constexpr const char* serviceName = "org.freedesktop.Notifications";
constexpr const char* servicePath = "/org/freedesktop/Notifications";
constexpr std::size_t listLimit = 200;
constexpr std::size_t historyLimit = 100;
constexpr std::size_t actionLimit = 3;
constexpr int shownToasts = 4;
constexpr auto afterHover = 2000ms;
constexpr int largestImage = 1024;

// Notification bodies may carry a little markup (<b>, <i>, <u>, <a href>, <img>)
// and the entities that go with it. Only the text is wanted.
std::string plain(const std::string& text) {
    std::string out;
    out.reserve(text.size());
    for (std::size_t i = 0; i < text.size(); ++i) {
        if (text[i] == '<') {
            const std::size_t end = text.find('>', i);
            // A lone "<" is text; a tag has a name right after it.
            const bool tag = end != std::string::npos && i + 1 < text.size() &&
                             (std::isalpha(static_cast<unsigned char>(text[i + 1])) ||
                              text[i + 1] == '/');
            if (tag) {
                if (text.compare(i, 3, "<br") == 0) out += ' ';
                i = end;
                continue;
            }
        }
        if (text[i] == '&') {
            static const std::pair<const char*, const char*> entities[] = {
                {"&amp;", "&"}, {"&lt;", "<"}, {"&gt;", ">"}, {"&quot;", "\""}, {"&apos;", "'"}};
            bool done = false;
            for (const auto& [entity, value] : entities) {
                const std::size_t length = std::strlen(entity);
                if (text.compare(i, length, entity) == 0) {
                    out += value;
                    i += length - 1;
                    done = true;
                    break;
                }
            }
            if (done) continue;
        }
        const char c = text[i];
        out += (c == '\n' || c == '\r' || c == '\t') ? ' ' : c;
    }
    return out;
}

// Reads the hint's variant if it has exactly this type.
bool enterVariant(sd_bus_message* message, const char* signature) {
    char type = 0;
    const char* contents = nullptr;
    if (sd_bus_message_peek_type(message, &type, &contents) <= 0 || type != 'v' ||
        std::strcmp(contents, signature) != 0)
        return false;
    return sd_bus_message_enter_container(message, 'v', signature) >= 0;
}

struct Hints {
    int urgency = 1;
    bool transient = false;
    bool resident = false;
    std::string desktopEntry, imagePath;
    std::shared_ptr<const Image> image;
};

// image-data is (width, height, rowstride, has_alpha, bits, channels, RGB or
// RGBA bytes); the icon code wants tightly packed ARGB.
std::shared_ptr<const Image> readImageData(sd_bus_message* message) {
    int width = 0, height = 0, stride = 0, alpha = 0, bits = 0, channels = 0;
    const void* data = nullptr;
    std::size_t length = 0;
    if (sd_bus_message_enter_container(message, 'r', "iiibiiay") < 0) return nullptr;
    const bool ok = sd_bus_message_read(message, "iiibii", &width, &height, &stride, &alpha,
                                        &bits, &channels) >= 0 &&
                    sd_bus_message_read_array(message, 'y', &data, &length) >= 0;
    sd_bus_message_exit_container(message);
    if (!ok || bits != 8 || (channels != 3 && channels != 4) || width <= 0 || height <= 0 ||
        width > largestImage || height > largestImage || stride < width * channels)
        return nullptr;
    // The last row may be short of its stride.
    const std::size_t needed =
        static_cast<std::size_t>(stride) * (height - 1) + static_cast<std::size_t>(width) * channels;
    if (length < needed) return nullptr;
    std::vector<unsigned char> argb(static_cast<std::size_t>(width) * height * 4);
    const auto* in = static_cast<const unsigned char*>(data);
    for (int y = 0; y < height; ++y) {
        const unsigned char* row = in + static_cast<std::size_t>(y) * stride;
        unsigned char* out = &argb[static_cast<std::size_t>(y) * width * 4];
        for (int x = 0; x < width; ++x, row += channels, out += 4) {
            out[0] = channels == 4 ? row[3] : 255;
            out[1] = row[0];
            out[2] = row[1];
            out[3] = row[2];
        }
    }
    return iconFromArgb(argb.data(), argb.size(), width, height);
}

Hints readHints(sd_bus_message* message) {
    Hints hints;
    if (sd_bus_message_enter_container(message, 'a', "{sv}") < 0) return hints;
    while (sd_bus_message_enter_container(message, 'e', "sv") > 0) {
        const char* key = nullptr;
        if (sd_bus_message_read_basic(message, 's', &key) <= 0) break;
        const std::string name = key;
        const auto text = [&](std::string& into) {
            if (enterVariant(message, "s")) {
                const char* value = nullptr;
                if (sd_bus_message_read_basic(message, 's', &value) > 0) into = value;
                sd_bus_message_exit_container(message);
            } else {
                sd_bus_message_skip(message, "v");
            }
        };
        if (name == "urgency") {
            // Clients send a byte, though some send other integers.
            std::uint8_t level = 1;
            if (enterVariant(message, "y")) {
                sd_bus_message_read_basic(message, 'y', &level);
                sd_bus_message_exit_container(message);
                hints.urgency = std::min<int>(level, 2);
            } else {
                sd_bus_message_skip(message, "v");
            }
        } else if (name == "transient" || name == "resident") {
            int flag = 0;
            if (enterVariant(message, "b")) {
                sd_bus_message_read_basic(message, 'b', &flag);
                sd_bus_message_exit_container(message);
            } else {
                sd_bus_message_skip(message, "v");
            }
            (name == "transient" ? hints.transient : hints.resident) = flag != 0;
        } else if (name == "desktop-entry") {
            text(hints.desktopEntry);
        } else if (name == "image-path" || name == "image_path") {
            text(hints.imagePath);
        } else if (name == "image-data" || name == "image_data" || name == "icon_data") {
            if (enterVariant(message, "(iiibiiay)")) {
                hints.image = readImageData(message);
                sd_bus_message_exit_container(message);
            } else {
                sd_bus_message_skip(message, "v");
            }
        } else {
            sd_bus_message_skip(message, "v");
        }
        if (sd_bus_message_exit_container(message) < 0) break;
    }
    sd_bus_message_exit_container(message);
    return hints;
}

std::string stateFile() {
    namespace fs = std::filesystem;
    fs::path dir;
    if (const char* chosen = std::getenv("NEWSHELL_STATE_DIR"); chosen && *chosen) {
        dir = chosen;
    } else if (const char* state = std::getenv("XDG_STATE_HOME"); state && *state) {
        dir = fs::path(state) / "newshell";
    } else if (const char* home = std::getenv("HOME"); home && *home) {
        dir = fs::path(home) / ".local" / "state" / "newshell";
    } else {
        return {};
    }
    return (dir / "notifications").string();
}

}  // namespace

bool Notification::hasDefault() const {
    return std::ranges::any_of(actions, [](const auto& action) { return action.first == "default"; });
}

const sd_bus_vtable Notifications::vtable_[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Notify", "susssasa{sv}i", "u", onNotify, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CloseNotification", "u", "", onClose, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetCapabilities", "", "as", onCapabilities, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetServerInformation", "", "ssss", onServerInformation,
                  SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_SIGNAL("NotificationClosed", "uu", 0),
    SD_BUS_SIGNAL("ActionInvoked", "us", 0),
    SD_BUS_VTABLE_END};

std::unique_ptr<Notifications> Notifications::connect() {
    std::unique_ptr<Notifications> service(new Notifications);
    try {
        service->setUp();
    } catch (const std::exception& error) {
        std::fprintf(stderr, "notifications unavailable: %s\n", error.what());
        return nullptr;
    }
    return service;
}

void Notifications::setUp() {
    const auto check = [](int result, const char* what) {
        if (result < 0)
            throw std::runtime_error(std::string(what) + ": " + std::strerror(-result));
    };
    icons_ = std::make_unique<Icons>(std::string(config::iconTheme));
    appIcons_ = std::make_unique<AppIcons>(std::string(config::iconTheme));
    check(sd_bus_open_user(&bus_), "connecting to the session bus");
    check(sd_bus_add_object_vtable(bus_, &object_, servicePath, serviceName, vtable_, this),
          "offering the service");
    const int named = sd_bus_request_name(bus_, serviceName, 0);
    if (named == -EEXIST || named == -EALREADY) {
        throw std::runtime_error("another notification daemon is already running");
    }
    check(named, "taking the name org.freedesktop.Notifications");
    statePath_ = stateFile();
    load();
}

Notifications::~Notifications() {
    sd_bus_slot_unref(object_);
    sd_bus_flush_close_unref(bus_);
}

int Notifications::fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }

short Notifications::events() const {
    const int events = bus_ ? sd_bus_get_events(bus_) : 0;
    return events > 0 ? static_cast<short>(events) : 0;
}

int Notifications::timeout() const {
    int wait = dbus::timeout(bus_);
    if (held_) return wait;
    const auto now = std::chrono::steady_clock::now();
    for (const Toast& toast : toasts_) {
        if (toast.sticky) continue;
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(toast.until - now).count();
        const int ms = static_cast<int>(std::clamp<long long>(left, 0, 1 << 30));
        wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

bool Notifications::process() {
    for (int turn = 0; bus_ && turn < 256; ++turn) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            std::fprintf(stderr, "notifications lost the session bus: %s\n",
                         std::strerror(-result));
            sd_bus_slot_unref(object_);
            object_ = nullptr;
            bus_ = sd_bus_close_unref(bus_);
            changed_ = true;
        }
    }
    if (!held_) {
        const auto now = std::chrono::steady_clock::now();
        const std::size_t before = toasts_.size();
        std::erase_if(toasts_, [&](const Toast& toast) { return !toast.sticky && toast.until <= now; });
        if (toasts_.size() != before) {
            pruneTransient();
            ++revision_;
            changed_ = true;
        }
    }
    return std::exchange(changed_, false);
}

// Forgets transient notifications whose toast has gone.
void Notifications::pruneTransient() {
    std::erase_if(list_, [&](const Notification& note) {
        return note.transient &&
               std::ranges::none_of(toasts_, [&](const Toast& toast) { return toast.id == note.id; });
    });
}

const Notification* Notifications::find(std::uint32_t id) const {
    for (const Notification& note : list_) {
        if (note.id == id) return &note;
    }
    return nullptr;
}

std::vector<std::uint32_t> Notifications::toasts() const {
    std::vector<std::uint32_t> ids;
    for (const Toast& toast : toasts_) {
        if (static_cast<int>(ids.size()) >= shownToasts) break;
        ids.push_back(toast.id);
    }
    return ids;
}

void Notifications::emitClosed(std::uint32_t id, std::uint32_t reason) {
    if (bus_)
        sd_bus_emit_signal(bus_, servicePath, serviceName, "NotificationClosed", "uu", id, reason);
}

// Removes a notification from the list and from the toasts.
void Notifications::close(std::uint32_t id, std::uint32_t reason, bool toHistory) {
    bool known = false;
    for (auto it = list_.begin(); it != list_.end(); ++it) {
        if (it->id != id) continue;
        known = true;
        if (toHistory && !it->transient) {
            history_.push_front(std::move(*it));
            if (history_.size() > historyLimit) history_.pop_back();
        }
        list_.erase(it);
        break;
    }
    known |= std::erase_if(toasts_, [&](const Toast& toast) { return toast.id == id; }) > 0;
    if (!known) return;
    emitClosed(id, reason);
    ++revision_;
    changed_ = true;
}

void Notifications::dismiss(std::uint32_t id) { close(id, 2, true); }

void Notifications::dismissApp(const std::string& app) {
    std::vector<std::uint32_t> ids;
    for (const Notification& note : list_) {
        if (note.app == app) ids.push_back(note.id);
    }
    for (const std::uint32_t id : ids) dismiss(id);
}

void Notifications::dismissAll() {
    std::vector<std::uint32_t> ids;
    for (const Notification& note : list_) ids.push_back(note.id);
    for (const std::uint32_t id : ids) dismiss(id);
    toasts_.clear();
    pruneTransient();
}

void Notifications::clearHistory() {
    if (history_.empty()) return;
    history_.clear();
    ++revision_;
    changed_ = true;
}

std::uint32_t Notifications::post(Notification note, int expireMs) {
    const std::uint32_t id = add(std::move(note), 0, expireMs);
    own_.insert(id);
    return id;
}

std::shared_ptr<const Image> Notifications::iconNamed(const std::string& name) { return icons_ ? icons_->named(name) : nullptr; }

void Notifications::invoke(std::uint32_t id, const std::string& key) {
    const Notification* note = find(id);
    if (!note) return;
    const bool resident = note->resident;
    if (own_.contains(id)) {
        invoked_.emplace_back(id, key);
        if (!resident) close(id, 2, true);
        return;
    }
    if (bus_) sd_bus_emit_signal(bus_, servicePath, serviceName, "ActionInvoked", "us", id, key.c_str());
    if (!resident) close(id, 2, true);
}

void Notifications::hideToast(std::uint32_t id) {
    if (std::erase_if(toasts_, [&](const Toast& toast) { return toast.id == id; }) > 0) {
        pruneTransient();
        ++revision_;
        changed_ = true;
    }
}

void Notifications::hideAllToasts() {
    if (toasts_.empty()) return;
    toasts_.clear();
    pruneTransient();
    ++revision_;
    changed_ = true;
}

void Notifications::holdToasts(bool held) {
    if (held == held_) return;
    held_ = held;
    if (!held) {
        // Leaving a toast gives it a moment more.
        const auto until = std::chrono::steady_clock::now() + afterHover;
        for (Toast& toast : toasts_) toast.until = std::max(toast.until, until);
    }
}

void Notifications::hold(bool on) {
    if (on && !holding_) heldCount_ = 0;
    holding_ = on;
}

int Notifications::endHold() {
    holding_ = false;
    return std::exchange(heldCount_, 0);
}

void Notifications::setDnd(bool on) {
    if (on == dnd_) return;
    dnd_ = on;
    // Toasts already up are not recalled, but a critical one is never hidden.
    ++revision_;
    changed_ = true;
    save();
}

void Notifications::setMuted(const std::string& app, bool mute) {
    if (mute) {
        muted_.insert(app);
        // Any toast of that app goes at once.
        std::erase_if(toasts_, [&](const Toast& toast) {
            const Notification* note = find(toast.id);
            return note && note->app == app;
        });
    } else {
        muted_.erase(app);
    }
    ++revision_;
    changed_ = true;
    save();
}

void Notifications::load() {
    if (statePath_.empty()) return;
    std::ifstream in(statePath_);
    std::string line;
    while (std::getline(in, line)) {
        if (line == "dnd 1") dnd_ = true;
        if (line.rfind("mute ", 0) == 0 && line.size() > 5) muted_.insert(line.substr(5));
    }
}

void Notifications::reloadMuted() {
    muted_.clear();
    const bool dnd = dnd_;
    load();
    dnd_ = dnd;  // do not disturb is a switch of the moment, not something a backup carries
    ++revision_;
    changed_ = true;
}

void Notifications::save() const {
    if (statePath_.empty()) return;
    std::error_code ignored;
    std::filesystem::create_directories(std::filesystem::path(statePath_).parent_path(), ignored);
    std::ofstream out(statePath_, std::ios::trunc);
    if (!out) return;
    out << "dnd " << (dnd_ ? 1 : 0) << '\n';
    for (const std::string& app : muted_) {
        // One per line; a name with a line break in it cannot be kept.
        if (app.find('\n') == std::string::npos) out << "mute " << app << '\n';
    }
}

std::uint32_t Notifications::add(Notification note, std::uint32_t replaces, int expireMs) {
    const bool replacing = replaces != 0 && find(replaces) != nullptr;
    if (replacing) {
        note.id = replaces;
        std::erase_if(list_, [&](const Notification& old) { return old.id == replaces; });
    } else {
        note.id = nextId_++;
        if (nextId_ == 0) nextId_ = 1;
    }
    note.time = std::chrono::system_clock::now();

    // A toast unless the app is muted (even critical ones: the mute is deliberate),
    // or Do Not Disturb is on and this is not critical.
    const bool quiet = dnd_ || holding_;
    const bool shown = !muted(note.app) && (note.urgency == 2 || !quiet);
    if (holding_ && !shown && !muted(note.app) && !note.transient && !replacing) ++heldCount_;
    std::erase_if(toasts_, [&](const Toast& toast) { return toast.id == note.id; });
    if (shown) {
        const bool sticky = expireMs == 0 || (expireMs < 0 && note.urgency == 2);
        const auto length = expireMs > 0 ? std::chrono::milliseconds(std::clamp(expireMs, 1500, 60000))
                                         : std::chrono::milliseconds(Settings::get().notificationSeconds() * 1000);
        toasts_.insert(toasts_.begin(),
                       Toast{note.id, std::chrono::steady_clock::now() + length, sticky});
        if (toasts_.size() > 12) toasts_.pop_back();
    }
    const std::uint32_t id = note.id;
    // A transient notification is a toast and nothing more: it is listed only
    // while the toast shows (pruneTransient), and not at all if there is none.
    if (!note.transient || shown) {
        list_.push_front(std::move(note));
        while (list_.size() > listLimit) {
            history_.push_front(std::move(list_.back()));
            list_.pop_back();
        }
        while (history_.size() > historyLimit) history_.pop_back();
    }
    ++revision_;
    changed_ = true;
    return id;
}

int Notifications::onNotify(sd_bus_message* message, void* data, sd_bus_error*) {
    auto& self = *static_cast<Notifications*>(data);
    const char *app = nullptr, *icon = nullptr, *summary = nullptr, *body = nullptr;
    std::uint32_t replaces = 0;
    int expire = -1;
    if (sd_bus_message_read(message, "susss", &app, &replaces, &icon, &summary, &body) < 0)
        return sd_bus_reply_method_errorf(message, SD_BUS_ERROR_INVALID_ARGS, "bad arguments");

    Notification note;
    note.app = clipped(app, 60);
    note.summary = clipped(plain(summary), 200);
    note.body = clipped(plain(body), 1000);

    if (sd_bus_message_enter_container(message, 'a', "s") >= 0) {
        const char *key = nullptr, *label = nullptr;
        while (sd_bus_message_read_basic(message, 's', &key) > 0) {
            if (sd_bus_message_read_basic(message, 's', &label) <= 0) break;
            if (note.actions.size() < actionLimit + 1 && *key)
                note.actions.emplace_back(clipped(key, 60), clipped(plain(label), 40));
        }
        sd_bus_message_exit_container(message);
    }
    const Hints hints = readHints(message);
    sd_bus_message_read(message, "i", &expire);

    note.urgency = hints.urgency;
    note.transient = hints.transient;
    note.resident = hints.resident;
    if (note.app.empty()) note.app = hints.desktopEntry.empty() ? "Notification" : hints.desktopEntry;

    // The best picture on offer: sent pixels, a path, the app's icon name, then
    // whatever the app's desktop entry says.
    note.icon = hints.image;
    const auto named = [&](std::string name) -> std::shared_ptr<const Image> {
        if (name.rfind("file://", 0) == 0) name = name.substr(7);
        return name.empty() ? nullptr : self.icons_->named(name);
    };
    if (!note.icon) note.icon = named(hints.imagePath);
    if (!note.icon) note.icon = named(icon ? icon : "");
    if (!note.icon && !hints.desktopEntry.empty()) note.icon = self.appIcons_->forApp(hints.desktopEntry);
    if (!note.icon) note.icon = self.appIcons_->forApp(note.app);

    const std::uint32_t id = self.add(std::move(note), replaces, expire);
    return sd_bus_reply_method_return(message, "u", id);
}

int Notifications::onClose(sd_bus_message* message, void* data, sd_bus_error*) {
    auto& self = *static_cast<Notifications*>(data);
    std::uint32_t id = 0;
    if (sd_bus_message_read(message, "u", &id) < 0)
        return sd_bus_reply_method_errorf(message, SD_BUS_ERROR_INVALID_ARGS, "bad arguments");
    // The app took it back: gone, and not worth keeping a record of.
    self.close(id, 3, false);
    return sd_bus_reply_method_return(message, "");
}

int Notifications::onCapabilities(sd_bus_message* message, void*, sd_bus_error*) {
    sd_bus_message* reply = nullptr;
    int r = sd_bus_message_new_method_return(message, &reply);
    if (r < 0) return r;
    r = sd_bus_message_append(reply, "as", 4, "body", "actions", "icon-static", "persistence");
    if (r >= 0) r = sd_bus_send(nullptr, reply, nullptr);
    sd_bus_message_unref(reply);
    return r;
}

int Notifications::onServerInformation(sd_bus_message* message, void*, sd_bus_error*) {
    return sd_bus_reply_method_return(message, "ssss", "NewShell", "NewShell", NEWSHELL_VERSION, "1.2");
}
