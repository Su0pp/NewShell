#include "dock.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>

#include <nlohmann/json.hpp>

#include "app.hpp"
#include "menu.hpp"
#include "steamicons.hpp"

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace {

constexpr float panelHeight = 64, margin = 8, padding = 6, gap = 4, separator = 13;
constexpr float fullCell = 52, iconShare = 38.0f / 52.0f;
constexpr float cardWidth = 280, cardHeight = 213, cardPadding = 8, shotWidth = 264, shotHeight = 165;
constexpr int surfaceDepth = Dock::depth + 8 + static_cast<int>(cardHeight) + 28;

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}

std::string lastPart(const std::string& text, char at) {
    const std::size_t found = text.rfind(at);
    return found == std::string::npos ? text : text.substr(found + 1);
}

theme::Color faded(theme::Color color, float opacity) {
    color.a *= std::clamp(opacity, 0.0f, 1.0f);
    return color;
}

int until(std::chrono::steady_clock::time_point at) {
    return std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(at - std::chrono::steady_clock::now()).count()));
}

TextStyle textStyle(theme::Color color, float size = theme::textMd) { return {theme::fontText, size, theme::weightText, color}; }
TextStyle iconStyle(theme::Color color, float size) { return {theme::fontIcon, size, 400, color, true}; }

}  // namespace

// ---- What is in it --------------------------------------------------------------------

DockModel::DockModel(App& app) : app_(app) {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    file_ = (state && *state ? std::string(state) : std::string(home ? home : "") + "/.local/state") + "/newshell/dock.json";
    read();
    scan();
}

void DockModel::reload() {
    read();
    dirty_ = true;
}

void DockModel::read() {
    pins_.clear();
    std::ifstream in(file_);
    if (!in) {
        pins_ = LauncherPrefs().favorites();
        return;
    }
    try {
        const Json json = Json::parse(in);
        for (const Json& pin : json.at("pins"))
            if (pin.is_string() && pins_.size() < 100) pins_.push_back(pin.get<std::string>());
    } catch (const std::exception&) {
        // A damaged file starts over.
    }
}

void DockModel::save() const {
    std::error_code error;
    fs::create_directories(fs::path(file_).parent_path(), error);
    const std::string temporary = file_ + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return;
        out << Json{{"pins", pins_}}.dump(1, ' ', false, Json::error_handler_t::replace) << '\n';
    }
    fs::rename(temporary, file_, error);
}

void DockModel::scan() {
    scanned_ = std::chrono::steady_clock::now();
    entries_ = scanApplications();
    byName_.clear();
    byProgram_.clear();
    // A window class is an entry's file name or what the entry says it is; the last part of a reversed address
    // and the program's name are weaker clues.
    for (std::size_t i = 0; i < entries_.size(); ++i) byName_.emplace(lowered(entries_[i].id), i);
    for (std::size_t i = 0; i < entries_.size(); ++i)
        if (!entries_[i].wmClass.empty()) byName_.emplace(lowered(entries_[i].wmClass), i);
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        byProgram_.emplace(lowered(lastPart(entries_[i].id, '.')), i);
        const std::vector<std::string> words = execArguments(entries_[i]);
        // "steam steam://rungameid/10" is not what Steam's own window belongs to.
        if (words.size() == 1) byProgram_.emplace(lowered(lastPart(words.front(), '/')), i);
    }
}

const DesktopApp* DockModel::entry(const std::string& id) const {
    const auto found = byName_.find(lowered(id));
    return found == byName_.end() ? nullptr : &entries_[found->second];
}

const DesktopApp* DockModel::entryFor(const std::string& appId) const {
    const std::string key = lowered(appId);
    if (key.empty()) return nullptr;
    if (const DesktopApp* found = entry(key)) return found;
    if (key.starts_with("steam_app_")) {
        const std::string wanted = "rungameid/" + key.substr(10);
        for (const DesktopApp& app : entries_) {
            const std::size_t at = app.exec.find(wanted);
            if (at == std::string::npos) continue;
            const std::size_t end = at + wanted.size();
            if (end >= app.exec.size() || !std::isdigit(static_cast<unsigned char>(app.exec[end]))) return &app;
        }
        return nullptr;
    }
    for (const std::string& name : {key, lastPart(key, '.')})
        if (const auto found = byProgram_.find(name); found != byProgram_.end()) return &entries_[found->second];
    return nullptr;
}

std::shared_ptr<const Image> DockModel::iconFor(const DockApp& app, int pid) {
    if (const auto known = icons_.find(app.key); known != icons_.end()) return known->second;
    std::shared_ptr<const Image> icon;
    bool settled = true;
    if (app.app) icon = app_.entryIcon(*app.app, settled);
    else if (app.key.starts_with("class:steam_app_") && !steamGameIn("steam://run/" + app.key.substr(16)).empty())
        icon = app_.steamIcon(app.key.substr(16), settled);
    if (!icon && !app.windows.empty()) icon = app_.bigAppIcon(app.windows.front().appId, pid);
    if (icon && settled) icons_[app.key] = icon;
    return icon;
}

const DockApp* DockModel::find(const std::string& key) const {
    const auto found = std::ranges::find(apps_, key, &DockApp::key);
    return found == apps_.end() ? nullptr : &*found;
}

int DockModel::timeout() const { return dirty_ ? until(listed_ + 60ms) : -1; }

bool DockModel::tick() {
    // Events come in bursts (a workspace switch is several).
    if (!dirty_ || std::chrono::steady_clock::now() < listed_ + 60ms) return false;
    return refresh();
}

bool DockModel::refresh() {
    dirty_ = false;
    listed_ = std::chrono::steady_clock::now();
    const WindowManager* wm = app_.wm();
    std::vector<WindowManager::Client> clients = wm ? wm->clients(true) : std::vector<WindowManager::Client>{};
    std::erase_if(clients, [](const auto& client) { return client.appId.empty() && client.title.empty(); });

    // Windows keep the order they turned up in, whatever has the focus.
    std::erase_if(seen_, [&](const std::string& address) {
        return std::ranges::find(clients, address, &WindowManager::Client::address) == clients.end();
    });
    for (const auto& client : clients)
        if (std::ranges::find(seen_, client.address) == seen_.end()) seen_.push_back(client.address);
    std::ranges::stable_sort(clients, {}, [&](const auto& client) { return std::ranges::find(seen_, client.address) - seen_.begin(); });

    // Something was installed since: look again, but not all the time.
    const bool unknown = std::ranges::any_of(clients, [&](const auto& c) { return !entryFor(c.appId); }) ||
                         std::ranges::any_of(pins_, [&](const std::string& pin) { return !entry(pin); });
    if (unknown && std::chrono::steady_clock::now() - scanned_ > 60s) scan();

    std::string focus;
    if (wm) {
        for (const std::string& monitor : app_.outputNames())
            if (const auto window = wm->activeWindowOn(monitor)) focus = window->key;
        if (focus.starts_with("0x")) focus.erase(0, 2);
    }

    std::vector<DockApp> apps;
    for (const std::string& pin : pins_) {
        const DesktopApp* found = entry(pin);
        if (!found || std::ranges::find(apps, found->id, &DockApp::key) != apps.end()) continue;
        DockApp app;
        app.key = found->id;
        app.name = found->name;
        app.app = *found;
        app.pinned = true;
        apps.push_back(std::move(app));
    }
    for (const auto& client : clients) {
        const DesktopApp* found = entryFor(client.appId);
        const std::string key = found ? found->id : "class:" + (client.appId.empty() ? client.title : client.appId);
        auto app = std::ranges::find(apps, key, &DockApp::key);
        if (app == apps.end()) {
            DockApp added;
            added.key = key;
            if (found) {
                added.name = found->name;
                added.app = *found;
            } else if (client.appId == SettingsWindow::appId) {
                added.name = "Settings";
            } else if (client.appId.empty() || client.appId.starts_with("steam_app_")) {
                added.name = client.title;
            } else {
                added.name = lastPart(client.appId, '.');
                added.name[0] = static_cast<char>(std::toupper(static_cast<unsigned char>(added.name[0])));
            }
            app = apps.insert(apps.end(), std::move(added));
        }
        const std::string address = client.address.starts_with("0x") ? client.address.substr(2) : client.address;
        app->focused |= !focus.empty() && address == focus;
        app->windows.push_back(client);
    }
    for (DockApp& app : apps) app.icon = iconFor(app, app.windows.empty() ? 0 : app.windows.front().pid);

    std::vector<std::string> covered;
    if (wm && Settings::get().dock() == static_cast<int>(DockMode::WhenEmpty)) {
        for (const auto& space : wm->spaces()) {
            if (!space.active) continue;
            if (std::ranges::any_of(clients, [&](const auto& c) { return c.workspace == space.name && (c.monitor.empty() || c.monitor == space.monitor); }))
                covered.push_back(space.monitor);
        }
    }

    const auto same = [](const DockApp& a, const DockApp& b) {
        return a.key == b.key && a.name == b.name && a.icon == b.icon && a.pinned == b.pinned && a.focused == b.focused &&
               std::ranges::equal(a.windows, b.windows, [](const auto& c, const auto& d) {
                   return c.address == d.address && c.title == d.title && c.focusOrder == d.focusOrder;
               });
    };
    if (covered == covered_ && std::ranges::equal(apps, apps_, same)) return false;
    apps_ = std::move(apps);
    covered_ = std::move(covered);
    return true;
}

bool DockModel::covered(const std::string& monitor) const { return std::ranges::find(covered_, monitor) != covered_.end(); }

void DockModel::launch(const std::string& key) {
    const DockApp* app = find(key);
    if (!app || !app->app) return;
    LauncherPrefs().recordLaunch(app->app->id);
    launchApplication(*app->app);
}

void DockModel::activate(const std::string& key, int step) {
    refresh();
    const DockApp* app = find(key);
    if (!app) return;
    if (app->windows.empty()) {
        launch(key);
        return;
    }
    if (!app_.wm()) return;
    // The one used last; from an app that has the focus, the next one.
    std::size_t at = 0;
    for (std::size_t i = 0; i < app->windows.size(); ++i)
        if (app->windows[i].focusOrder < app->windows[at].focusOrder) at = i;
    if (app->focused) {
        const auto count = static_cast<int>(app->windows.size());
        at = static_cast<std::size_t>((static_cast<int>(at) + step + count) % count);
    }
    app_.wm()->focusClient(app->windows[at].address);
}

bool DockModel::pinnable(const std::string& key) const { return entry(key) != nullptr; }

bool DockModel::pinned(const std::string& key) const {
    return std::ranges::any_of(pins_, [&](const std::string& pin) { return lowered(pin) == lowered(key); });
}

void DockModel::setPinned(const std::string& key, bool pin) {
    if (pin == pinned(key)) return;
    if (pin) pins_.push_back(key);
    else std::erase_if(pins_, [&](const std::string& p) { return lowered(p) == lowered(key); });
    save();
    if (pin && !entry(key)) scan();
    dirty_ = true;
}

void DockModel::pinAt(const std::string& key, std::size_t position) {
    if (!pinnable(key)) return;
    std::erase_if(pins_, [&](const std::string& p) { return lowered(p) == lowered(key); });
    // Positions count the pins that are shown; an app that is gone for now keeps its pin.
    std::size_t at = 0;
    for (std::size_t shown = 0; at < pins_.size() && shown < position; ++at) shown += entry(pins_[at]) != nullptr;
    pins_.insert(pins_.begin() + static_cast<std::ptrdiff_t>(at), key);
    save();
    refresh();
}

// ---- One monitor's dock ---------------------------------------------------------------

Dock::Dock(App& app, wl_output* output, std::string outputName, DockMode mode)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "newshell-dock"), outputName_(std::move(outputName)), mode_(mode),
      top_(app.atBottom()) {
    zwlr_layer_surface_v1_set_anchor(layer_, static_cast<std::uint32_t>(top_ ? ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP : ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM));
    zwlr_layer_surface_v1_set_size(layer_, usualWidth, static_cast<std::uint32_t>(surfaceDepth));
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, mode_ == DockMode::Always ? depth : 0);
    height_ = surfaceDepth;
    shown_.setTarget(wanted() ? 1.0f : 0.0f);
    map();
}

bool Dock::wanted() const {
    if (mode_ == DockMode::Always || menu_ || !dragKey_.empty() || popupOpen_) return true;
    return revealed_ || (mode_ == DockMode::WhenEmpty && !app_.dock().covered(outputName_));
}

void Dock::changed() {
    if (!popupKey_.empty() && popupOpen_) {
        const DockApp* app = app_.dock().find(popupKey_);
        if (!app || (cards_ && app->windows.empty())) closePopup();
        else if (cards_ && Settings::get().dockPreviews() && app_.windowCapture())
            for (const auto& window : app->windows) shots_[window.address];  // one that opened meanwhile
    }
    requestRedraw();
}

void Dock::menuClosed() {
    if (!menu_) return;
    menu_ = false;
    if (!pointer_) hideAt_ = Clock::now() + 500ms;
    requestRedraw();
}

int Dock::timeout() const {
    int wait = -1;
    const auto soon = [&](int ms) { wait = wait < 0 ? ms : std::min(wait, ms); };
    for (const auto& at : {revealAt_, hideAt_, openAt_, closeAt_})
        if (at) soon(until(*at));
    if (popupOpen_ && cards_ && app_.windowCapture()) {
        const auto interval = app_.windowCapture()->gpu() ? 33ms : 250ms;
        for (const auto& [address, shot] : shots_)
            if (!shot.waiting && shot.failures < 3) soon(until(shot.asked + interval));
    }
    return wait;
}

void Dock::tick() {
    const auto now = Clock::now();
    const auto due = [&](std::optional<Clock::time_point>& at) {
        if (!at || now < *at) return false;
        at.reset();
        return true;
    };
    if (due(revealAt_)) {
        revealed_ = true;
        requestRedraw();
    }
    if (due(hideAt_)) {
        revealed_ = false;
        requestRedraw();
    }
    if (due(openAt_)) openPopup(wantKey_);
    if (due(closeAt_)) closePopup();
    askForPictures();
    fit();
}

// ---- The popup ------------------------------------------------------------------------

void Dock::openPopup(const std::string& key) {
    if (key.empty() || (popupOpen_ && key == popupKey_) || menu_ || !dragKey_.empty()) return;
    app_.dock().refresh();  // titles, as they are now
    const DockApp* app = app_.dock().find(key);
    if (!app) return;
    const bool fresh = popup_.value() < 0.05f;
    popupKey_ = key;
    popupOpen_ = true;
    cards_ = !app->windows.empty();
    shots_.clear();
    if (cards_ && Settings::get().dockPreviews() && app_.captureWindows())
        for (const auto& window : app->windows) shots_[window.address];
    popup_.setTarget(1.0f);
    if (fresh) popupX_.jump(-1);  // starts right over the app
    askForPictures();
    requestRedraw();
}

void Dock::closePopup() {
    closeAt_.reset();
    openAt_.reset();
    if (!popupOpen_) return;
    popupOpen_ = false;
    popup_.setTarget(0.0f);
    if (!pointer_ && revealed_ && !hideAt_) hideAt_ = Clock::now() + 200ms;
    requestRedraw();
}

// The surface is always tall enough for the popup (making it so only then would take the pointer off it for a
// moment), but not wider than it has to be: its buffers cost memory.
void Dock::fit() {
    const int monitor = app_.monitorWidth(outputName_);
    if (monitor <= 0) return;
    const int needed = static_cast<int>(static_cast<float>(app_.dock().apps().size() + 1) * (fullCell + gap) + separator + 2 * (padding + margin));
    const int width = std::min(monitor, std::max(usualWidth, needed));
    if (width == wide_) return;
    wide_ = width;
    zwlr_layer_surface_v1_set_size(layer_, static_cast<std::uint32_t>(width), static_cast<std::uint32_t>(surfaceDepth));
    wl_surface_commit(surface_);
}

void Dock::askForPictures() {
    WindowCapture* captures = app_.windowCapture();
    if (!popupOpen_ || !cards_ || !captures || app_.overviewOpen()) return;
    const auto now = Clock::now();
    const auto interval = captures->gpu() ? 33ms : 250ms;
    const int edge = static_cast<int>(shotWidth * static_cast<float>(scale120_) / 120.0f + 0.5f);
    while (!captures->busy()) {
        // The one that waited longest, so that all of many windows move.
        auto next = shots_.end();
        for (auto it = shots_.begin(); it != shots_.end(); ++it)
            if (!it->second.waiting && it->second.failures < 3 && now >= it->second.asked + interval && (next == shots_.end() || it->second.asked < next->second.asked))
                next = it;
        if (next == shots_.end()) return;
        next->second.waiting = true;
        next->second.asked = now;
        captures->request(next->first, edge);
    }
}

void Dock::capturesArrived(const std::vector<WindowCapture::Result>& results) {
    bool any = false;
    for (const WindowCapture::Result& result : results) {
        const auto found = shots_.find(result.address);
        if (found == shots_.end()) continue;
        Shot& shot = found->second;
        shot.waiting = false;
        if (!result.image) {
            ++shot.failures;
            continue;
        }
        shot.failures = 0;
        shot.image = result.image;
        if (result.width > 0 && result.height > 0) shot.aspect = static_cast<float>(result.width) / static_cast<float>(result.height);
        any = true;
    }
    if (any) requestRedraw();
}

// ---- The pointer ----------------------------------------------------------------------

bool Dock::pointerMoved(float x, float y) {
    const bool other = LayerWindow::pointerMoved(x, y);
    hideAt_.reset();
    if (!revealed_ && !revealAt_) revealAt_ = Clock::now() + 120ms;  // not for a pointer that only brushes the edge
    if (!pressKey_.empty()) {
        if (dragKey_.empty() && std::abs(x - pressX_) > 8 && app_.dock().pinnable(pressKey_)) {
            dragKey_ = pressKey_;
            closePopup();
        }
        if (!dragKey_.empty()) requestRedraw();
        return other;
    }
    const Control over = ui_.hovered();
    const bool inPopup = popupOpen_ && x >= popupRect_.x && x < popupRect_.x + popupRect_.width && y >= popupRect_.y &&
                         y < popupRect_.y + popupRect_.height;
    if (over.kind == ControlKind::DockItem) {
        closeAt_.reset();
        if (popupOpen_) {
            wantKey_ = over.id;
            openPopup(over.id);
        } else if (wantKey_ != over.id || (!openAt_ && other)) {
            wantKey_ = over.id;
            openAt_ = Clock::now() + 350ms;
        }
    } else if (inPopup) {
        closeAt_.reset();
    } else {
        wantKey_.clear();
        openAt_.reset();
        if (popupOpen_ && !closeAt_) closeAt_ = Clock::now() + 220ms;
    }
    return other;
}

void Dock::pointerLeft() {
    LayerWindow::pointerLeft();
    pressKey_.clear();
    dragKey_.clear();
    revealAt_.reset();
    openAt_.reset();
    wantKey_.clear();
    if (popupOpen_ && !closeAt_) closeAt_ = Clock::now() + 220ms;
    if (revealed_) hideAt_ = Clock::now() + 450ms;
}

void Dock::pointerButton(bool pressed) {
    if (pressed) {
        ui_.press();
        closing_ = app_.launcherAround();  // this click may be what closes it: it does not open it again
        if (ui_.hovered().kind == ControlKind::DockItem && pointer_) {
            pressKey_ = ui_.hovered().id;
            pressX_ = pointer_->first;
        }
        requestRedraw();
        return;
    }
    const Control clicked = ui_.release();
    const std::string dragged = std::exchange(dragKey_, {});
    pressKey_.clear();
    requestRedraw();
    DockModel& model = app_.dock();
    if (!dragged.empty()) {
        dragKey_ = dragged;  // the place is worked out as it was shown
        const std::size_t position = dropPosition();
        dragKey_.clear();
        if (position != std::string::npos) model.pinAt(dragged, position);
        app_.dockChanged();
        return;
    }
    switch (clicked.kind) {
        case ControlKind::DockLauncher:
            closePopup();
            if (closing_) app_.closeLauncher();
            else app_.openLauncher(outputName_);
            break;
        case ControlKind::DockItem: {
            const DockApp* app = model.find(clicked.id);
            if (app && app->windows.empty()) items_[clicked.id].jump.kick(9.0f);
            closePopup();
            model.activate(clicked.id);
            break;
        }
        case ControlKind::DockCard:
            closePopup();
            if (app_.wm()) app_.wm()->focusClient(clicked.id);
            break;
        case ControlKind::DockClose:
            if (app_.wm()) app_.wm()->closeClient(clicked.id);
            break;
        default: break;
    }
}

void Dock::pointerMiddle() {
    const Control over = ui_.hovered();
    if (over.kind == ControlKind::DockItem) {
        items_[over.id].jump.kick(9.0f);
        app_.dock().launch(over.id);
        requestRedraw();
    } else if (over.kind == ControlKind::DockCard && app_.wm()) {
        app_.wm()->closeClient(over.id);
    }
}

void Dock::pointerScrolled(int steps) {
    const Control over = ui_.hovered();
    if (over.kind != ControlKind::DockItem) return;
    const DockApp* app = app_.dock().find(over.id);
    if (app && !app->windows.empty()) app_.dock().activate(over.id, steps > 0 ? 1 : -1);
}

void Dock::pointerSecondary() {
    if (!pointer_) return;
    const Control over = ui_.hovered();
    DockModel& model = app_.dock();
    std::vector<MenuEntry> entries;
    if (over.kind == ControlKind::DockItem) {
        model.refresh();
        const DockApp* app = model.find(over.id);
        if (!app) return;
        const std::string key = app->key;
        App& shell = app_;
        for (const auto& window : app->windows) {
            if (entries.size() >= 8) break;
            entries.push_back({window.title.empty() ? app->name : window.title, "\U000F08C6", [&shell, address = window.address] {
                                   if (shell.wm()) shell.wm()->focusClient(address);
                               }});
        }
        const std::size_t windows = entries.size();
        if (app->app) entries.push_back({app->windows.empty() ? "Open" : "New window", "\U000F0415", [&shell, key] { shell.dock().launch(key); }});
        if (model.pinnable(key)) {
            const bool pinned = app->pinned;
            entries.push_back({pinned ? "Unpin from dock" : "Pin to dock", pinned ? "\U000F0404" : "\U000F0403",
                               [&shell, key, pinned] { shell.dock().setPinned(key, !pinned); }});
        }
        if (windows > 0 && entries.size() > windows) entries[windows].divided = true;
        if (!app->windows.empty()) {
            std::vector<std::string> addresses;
            for (const auto& window : app->windows) addresses.push_back(window.address);
            entries.push_back({addresses.size() == 1 ? "Close window" : "Close all windows", "\U000F0156",
                               [&shell, addresses] {
                                   for (const std::string& address : addresses)
                                       if (shell.wm()) shell.wm()->closeClient(address);
                               },
                               true, true});
        }
    } else if (over.kind != ControlKind::DockCard && over.kind != ControlKind::DockClose) {
        App& shell = app_;
        entries.push_back({"Shell settings", "\U000F0493", [&shell] { shell.openSettings(); }});
    }
    if (entries.empty()) return;
    closePopup();
    menu_ = true;
    app_.openMenu(outputName_, pointer_->first + static_cast<float>(std::max(0, app_.monitorWidth(outputName_) - width_)) / 2, static_cast<float>(depth + 4), !top_, std::move(entries));
}

// ---- Drawing --------------------------------------------------------------------------

float Dock::cell() const {
    const auto count = static_cast<float>(app_.dock().apps().size() + 1);
    const float room = static_cast<float>(width_) - 2 * margin - 2 * padding - separator;
    return std::clamp(room / count - gap, 24.0f, fullCell);
}

// Where among the pins the dragged app would land; npos for an app that is not pinned and stays that way.
std::size_t Dock::dropPosition() const {
    if (!pointer_ || dragKey_.empty()) return std::string::npos;
    std::size_t pins = 0;
    bool pinned = false;
    for (const DockApp& app : app_.dock().apps()) {
        if (app.key == dragKey_) pinned = app.pinned;
        else pins += app.pinned;
    }
    const float step = cell() + gap;
    const float start = panel_.x + padding + step;  // after the launcher's button
    const float at = (pointer_->first - start) / step;
    if (!pinned && at > static_cast<float>(pins) + 0.6f) return std::string::npos;
    return static_cast<std::size_t>(std::clamp(std::floor(at), 0.0f, static_cast<float>(pins)));
}

bool Dock::advance(float seconds) {
    const std::vector<DockApp>& apps = app_.dock().apps();
    shown_.setTarget(wanted() ? 1.0f : 0.0f);
    shown_.step(seconds);
    popup_.step(seconds);
    popupX_.step(seconds);
    if (!popupOpen_ && popup_.value() <= 0.01f && popup_.resting()) {
        shots_.clear();
        cards_ = false;
    }

    // The order shown: the dragged app where it would land.
    std::vector<const DockApp*> pins, running;
    const DockApp* dragged = nullptr;
    for (const DockApp& app : apps) {
        if (app.key == dragKey_) dragged = &app;
        else (app.pinned ? pins : running).push_back(&app);
    }
    if (dragged) {
        const std::size_t position = dropPosition();
        if (position == std::string::npos) running.push_back(dragged);
        else pins.insert(pins.begin() + static_cast<std::ptrdiff_t>(std::min(position, pins.size())), dragged);
    }

    const float step = cell() + gap;
    const bool divided = !running.empty();
    const float width = 2 * padding + static_cast<float>(1 + apps.size()) * step - gap + (divided ? separator : 0);
    // Places are kept from the middle of the monitor, so that the dock grows to both sides.
    float x = -width / 2 + padding + step;
    std::set<std::string> here;
    const auto put = [&](const DockApp& app) {
        Item& item = items_[app.key];
        here.insert(app.key);
        item.icon = app.icon;
        item.leaving = false;
        item.x.setTarget(x);
        if (!item.placed) item.x.jump(x);
        item.placed = true;
        item.present.setTarget(1.0f);
        x += step;
    };
    for (const DockApp* app : pins) put(*app);
    if (divided) x += separator;
    for (const DockApp* app : running) put(*app);

    bool moving = !shown_.resting() || !popup_.resting() || !popupX_.resting();
    for (auto it = items_.begin(); it != items_.end();) {
        Item& item = it->second;
        if (!here.contains(it->first)) {
            item.leaving = true;
            item.present.setTarget(0.0f);
        }
        item.x.step(seconds);
        item.present.step(seconds);
        item.jump.step(seconds);
        if (item.leaving && item.present.resting()) {
            it = items_.erase(it);
            moving = true;
            continue;
        }
        moving |= !item.x.resting() || !item.present.resting() || !item.jump.resting();
        ++it;
    }
    return moving;
}

Scene Dock::layout(Renderer& renderer) {
    Scene scene;
    const std::vector<DockApp>& apps = app_.dock().apps();
    const float w = static_cast<float>(width_), h = static_cast<float>(height_), middle = std::round(w / 2);
    const float size = cell(), step = size + gap;
    const auto fromEdge = [&](float distance, float height) { return top_ ? distance : h - distance - height; };
    const float away = (1 - shown_.value()) * (static_cast<float>(depth) + 8);

    // The panel reaches as far as what is on it.
    float left = -step / 2 - padding, right = step / 2 + padding;
    bool divided = false;
    float divider = 0;
    {
        const bool someRunning = std::ranges::any_of(apps, [&](const DockApp& a) { return !a.pinned; });
        const float full = 2 * padding + static_cast<float>(1 + apps.size()) * step - gap + (someRunning ? separator : 0);
        left = -full / 2;
        right = full / 2;
        for (const auto& [key, item] : items_) right = std::max(right, item.x.value() + size * std::min(1.0f, item.present.value()) + padding);
        for (const auto& [key, item] : items_)
            if (!item.leaving) left = std::min(left, item.x.value() - step - padding);
        std::size_t pins = 0;
        for (const DockApp& app : apps) pins += app.pinned;
        divided = someRunning && dragKey_.empty();
        divider = -full / 2 + padding + static_cast<float>(1 + pins) * step - gap / 2 + separator / 2;
    }
    panel_ = {middle + left, fromEdge(margin - away, panelHeight), right - left, panelHeight};
    if (shown_.value() > 0.01f) {
        scene.shapes.push_back({{panel_.x - 1, panel_.y - 1, panel_.width + 2, panel_.height + 2}, 21, faded(theme::outlineVariant, 0.55f)});
        scene.shapes.push_back({panel_, 20, theme::surfaceContainer});
        scene.hits.push_back({panel_, {ControlKind::Panel}});

        const float inset = (panelHeight - size) / 2;
        const Rect launcher{panel_.x + padding, panel_.y + inset, size, size};
        const Control open{ControlKind::DockLauncher};
        const float over = ui_.hoverAmount(open);
        const float round = size * (0.30f + 0.20f * over);
        const Rect tile{launcher.x + 5, launcher.y + 5, size - 10, size - 10};
        scene.shapes.push_back({tile, round, theme::mix(theme::primaryContainer, theme::onPrimaryContainer, theme::hoverLayer * over + theme::pressLayer * ui_.pressAmount(open))});
        scene.labels.push_back({tile, "\U000F003B", iconStyle(theme::onPrimaryContainer, size * 0.46f)});
        scene.hits.push_back({launcher, open});
        if (divided) scene.shapes.push_back({{std::round(middle + divider), panel_.y + 14, 1, panelHeight - 28}, 0, theme::outlineVariant});

        const auto draw = [&](const std::string& key, const Item& item, const DockApp* app) {
            const bool held = key == dragKey_ && pointer_;
            const float x = held ? pointer_->first - size / 2 : middle + item.x.value();
            const Rect box{x, panel_.y + inset, size, size};
            const Control control{ControlKind::DockItem, key};
            const float hover = held ? 1.0f : ui_.hoverAmount(control), press = ui_.pressAmount(control);
            std::vector<Shape>& shapes = held ? scene.top.shapes : scene.shapes;
            std::vector<Picture>& pictures = held ? scene.top.pictures : scene.pictures;
            const float layer = (app && app->focused ? 0.10f : 0.0f) + theme::hoverLayer * hover + theme::pressLayer * press;
            const float present = std::clamp(item.present.value(), 0.0f, 1.2f);
            if (layer > 0.004f) shapes.push_back({box, 14, faded(theme::onSurface, layer * present)});
            const float grown = size * iconShare * (1 + 0.08f * hover - 0.08f * press) * present;
            const float lift = item.jump.value() * 10 * (top_ ? 1.0f : -1.0f);
            const Rect picture{box.x + (size - grown) / 2, box.y + (size - grown) / 2 - 3 + lift, grown, grown};
            const float alpha = std::clamp(present, 0.0f, 1.0f);
            if (item.icon) {
                pictures.push_back({picture, 0, item.icon, alpha});
            } else {
                shapes.push_back({picture, grown * 0.28f, faded(theme::secondaryContainer, alpha)});
                std::vector<Label>& labels = held ? scene.top.labels : scene.labels;
                const std::string name = app ? app->name : "";
                std::size_t end = 1;
                while (end < name.size() && (static_cast<unsigned char>(name[end]) & 0xC0) == 0x80) ++end;
                if (!name.empty())
                    labels.push_back({picture, name.substr(0, end), {theme::fontText, grown * 0.5f, theme::weightBold, theme::onSecondaryContainer}, alpha});
            }
            if (app && !app->windows.empty()) {
                // A dot for each window, a bar when the app has the focus.
                const int dots = app->focused ? 1 : static_cast<int>(std::min<std::size_t>(3, app->windows.size()));
                const float dot = app->focused ? 16.0f : 4.0f, spread = dot + 3;
                float at = box.x + size / 2 - (static_cast<float>(dots) * spread - 3) / 2;
                for (int i = 0; i < dots; ++i, at += spread)
                    shapes.push_back({{at, box.y + size - 5, dot, 4}, 2, faded(app->focused ? theme::primary : theme::onSurfaceVariant, alpha)});
            }
            if (!item.leaving && !held) scene.hits.push_back({box, control});
        };
        for (const auto& [key, item] : items_)
            if (key != dragKey_) draw(key, item, app_.dock().find(key));
        if (const auto held = items_.find(dragKey_); !dragKey_.empty() && held != items_.end()) draw(dragKey_, held->second, app_.dock().find(dragKey_));
    }

    // The popup over an app.
    const float popup = popup_.value();
    const DockApp* app = app_.dock().find(popupKey_);
    const auto anchor = items_.find(popupKey_);
    if (popup > 0.01f && app && anchor != items_.end()) {
        Layer& layer = scene.top;
        const float alpha = std::clamp(popup, 0.0f, 1.0f);
        const float centre = middle + anchor->second.x.target() + size / 2;
        float width, height;
        std::size_t shown = 0;
        if (cards_) {
            const auto fit = static_cast<std::size_t>(std::max(1.0f, (w - 32) / cardWidth));
            shown = std::min(app->windows.size(), fit);
            width = static_cast<float>(shown) * cardWidth + 2 * 6;
            height = cardHeight + 12;
        } else {
            width = renderer.textWidth(app->name, textStyle(theme::onSurface)) + 28;
            height = 32;
        }
        const float target = std::clamp(centre - width / 2, margin, std::max(margin, w - margin - width));
        if (popupX_.value() < 0) popupX_.jump(target);
        if (popupX_.target() != target) {
            popupX_.setTarget(target);
            requestRedraw();
        }
        const float slide = (1 - popup) * -10;
        popupRect_ = {popupX_.value(), fromEdge(static_cast<float>(depth) + 6 + slide, height), width, height};
        const Rect& box = popupRect_;
        const float radius = cards_ ? 22 : 12;
        layer.shapes.push_back({{box.x - 1, box.y - 1, box.width + 2, box.height + 2}, radius + 1, faded(theme::outlineVariant, 0.8f * alpha)});
        layer.shapes.push_back({box, radius, faded(theme::surfaceContainerHigh, alpha)});
        if (popupOpen_) scene.hits.push_back({box, {ControlKind::Panel}});
        if (!cards_) {
            layer.labels.push_back({box, app->name, textStyle(theme::onSurface), alpha});
        }
        for (std::size_t i = 0; i < shown; ++i) {
            const auto& window = app->windows[i];
            const Rect card{box.x + 6 + static_cast<float>(i) * cardWidth, box.y + 6, cardWidth, cardHeight};
            const Control control{ControlKind::DockCard, window.address}, close{ControlKind::DockClose, window.address};
            const float over = std::max(ui_.hoverAmount(control), ui_.hoverAmount(close));
            if (over > 0.01f)
                layer.shapes.push_back({card, 16, faded(theme::onSurface, (theme::hoverLayer * over + theme::pressLayer * ui_.pressAmount(control)) * alpha)});
            const Rect title{card.x + cardPadding + 4, card.y + 4, card.width - 2 * cardPadding - 30, 30};
            layer.labels.push_back({title, window.title.empty() ? app->name : window.title, textStyle(theme::onSurface, theme::textSm), alpha, true});
            const Rect cross{card.x + card.width - cardPadding - 24, card.y + 7, 24, 24};
            const float onCross = ui_.hoverAmount(close);
            if (onCross > 0.01f) layer.shapes.push_back({cross, 12, faded(theme::errorContainer, onCross * alpha)});
            layer.labels.push_back({cross, "\U000F0156", iconStyle(theme::mix(theme::onSurfaceVariant, theme::onErrorContainer, onCross), 14), alpha});
            const Rect area{card.x + cardPadding, card.y + 38, shotWidth, shotHeight};
            const auto shot = shots_.find(window.address);
            if (shot != shots_.end() && shot->second.image) {
                const float scale = std::min(area.width / shot->second.aspect, area.height);
                const Rect picture{area.x + (area.width - scale * shot->second.aspect) / 2, area.y + (area.height - scale) / 2,
                                   scale * shot->second.aspect, scale};
                layer.pictures.push_back({picture, 8, shot->second.image, alpha});
            } else {
                layer.shapes.push_back({area, 10, faded(theme::surfaceContainerHighest, alpha)});
                if (app->icon) layer.pictures.push_back({{area.x + (area.width - 52) / 2, area.y + (area.height - 52) / 2, 52, 52}, 0, app->icon, alpha});
            }
            if (popupOpen_) {
                scene.hits.push_back({card, control});
                scene.hits.push_back({cross, close});
            }
        }
    }
    return scene;
}

void Dock::drawn() {
    const float h = static_cast<float>(height_);
    std::vector<Rect> areas;
    if (!wanted()) {
        // Only the edge itself, under where the dock comes out.
        areas.push_back({panel_.x, top_ ? 0 : h - 2, panel_.width, 2});
    } else {
        const float reach = static_cast<float>(depth);
        areas.push_back({panel_.x, top_ ? 0 : h - reach, panel_.width, reach});
        if (popupOpen_) {
            areas.push_back(popupRect_);
            areas.push_back({popupRect_.x, top_ ? reach : h - reach - 8, popupRect_.width, 8});
        }
    }
    setInput(areas);
}
