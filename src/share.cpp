#include "share.hpp"

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <format>
#include <nlohmann/json.hpp>
#include <string_view>

#include "app.hpp"

using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace share {
namespace {

std::string env(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

// One socket for each compositor of the user.
std::string socketPath() {
    const std::string dir = env("XDG_RUNTIME_DIR");
    if (dir.empty()) return {};
    std::string display = env("WAYLAND_DISPLAY");
    if (display.empty()) display = "wayland-0";
    std::ranges::replace(display, '/', '-');
    return dir + "/newshell-" + display + ".sock";
}

bool address(const std::string& path, sockaddr_un& out) {
    out = {};
    out.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof out.sun_path) return false;
    std::memcpy(out.sun_path, path.c_str(), path.size() + 1);
    return true;
}

// The text up to a mark, which is taken off the front together with it.
std::optional<std::string_view> until(std::string_view& text, std::string_view mark) {
    const std::size_t at = text.find(mark);
    if (at == std::string_view::npos) return std::nullopt;
    const std::string_view found = text.substr(0, at);
    text.remove_prefix(at + mark.size());
    return found;
}

// "5:hello": a length in bytes and that many of them.
std::optional<std::string_view> counted(std::string_view& text) {
    const auto digits = until(text, ":");
    std::size_t length = 0;
    if (!digits || digits->empty() || std::from_chars(digits->data(), digits->data() + digits->size(), length).ptr != digits->data() + digits->size() ||
        length > text.size())
        return std::nullopt;
    const std::string_view found = text.substr(0, length);
    text.remove_prefix(length);
    return found;
}

bool digits(std::string_view text) {
    return !text.empty() && text.size() < 21 && text.find_first_not_of("0123456789") == std::string_view::npos;
}

void parseWindows(std::string_view text, Request& request) {
    while (!text.empty()) {
        const auto id = until(text, "[HC>]"), appId = until(text, "[HT>]"), title = until(text, "[HE>]");
        if (!id || !appId || !title) break;
        Request::Window window{std::string(*id), std::string(*appId), std::string(*title), {}};
        // Older portals do not say which window of the compositor it is.
        const std::size_t mark = text.find("[HA>]");
        if (mark != std::string_view::npos && digits(text.substr(0, mark))) {
            std::uint64_t value = 0;
            std::from_chars(text.data(), text.data() + mark, value);
            if (value) window.address = std::format("{:#x}", value);
            text.remove_prefix(mark + 5);
        }
        if (digits(window.id)) request.windows.push_back(std::move(window));
    }
}

void parseScreens(std::string_view text, Request& request) {
    while (!text.empty()) {
        const auto name = counted(text);
        if (!name || !until(text, ";")) break;
        request.screens.emplace_back(*name);
    }
}

void parseWorkspaces(const std::string& newest, const std::string& second, const std::string& oldest, Request& request) {
    if (std::string_view text = newest; !text.empty()) {
        while (!text.empty()) {
            const auto id = until(text, "[HN>]");
            const auto name = id ? counted(text) : std::nullopt;
            if (!name || !text.starts_with("[HM>]")) break;
            text.remove_prefix(5);
            const auto amount = until(text, ":");
            if (!amount || !digits(*amount)) break;
            Request::Workspace workspace{"workspace-id:" + std::string(*id), std::string(*name), {}};
            bool whole = true;
            for (long i = std::strtol(std::string(*amount).c_str(), nullptr, 10); i > 0 && whole; --i) {
                const auto output = counted(text);
                whole = output.has_value();
                if (whole && workspace.output.empty()) workspace.output = *output;
            }
            if (!whole || !text.starts_with("[HE>]")) break;
            text.remove_prefix(5);
            if (digits(*id)) request.workspaces.push_back(std::move(workspace));
        }
        return;
    }
    if (std::string_view text = second; !text.empty()) {
        while (!text.empty()) {
            const auto name = counted(text);
            if (!name || !text.starts_with(":")) break;
            text.remove_prefix(1);
            const auto id = until(text, ";");
            if (!id || !digits(*id)) break;
            request.workspaces.push_back({"workspace-id:" + std::string(*id), std::string(*name), {}});
        }
        return;
    }
    std::string_view text = oldest;
    while (const auto name = until(text, "[HN>]"))
        if (!name->empty()) request.workspaces.push_back({"workspace:" + std::string(*name), std::string(*name), {}});
}

}  // namespace

Request parse(const std::string& text) {
    Request request;
    const Json json = Json::parse(text, nullptr, false);
    if (json.is_discarded() || !json.is_object()) return request;
    const auto list = [&](const char* key) {
        const auto it = json.find(key);
        return it != json.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    request.wlr = list("for") == "wlr";
    request.remember = list("remember") == "yes";
    parseWindows(list("windows"), request);
    parseScreens(list("screens"), request);
    parseWorkspaces(list("workspaces3"), list("workspaces2"), list("workspaces"), request);
    return request;
}

// ---- The program the portal starts -----------------------------------------------------------

bool isPicker(int argc, char** argv) {
    const std::string_view path = argc > 0 && argv[0] ? argv[0] : "";
    const std::string_view name = path.substr(path.rfind('/') + 1);
    if (name == "newshell-share-picker" || (argc > 1 && std::string_view(argv[1]) == "share-picker")) return true;
    // Named in xdph.conf directly: the portal gives nothing but its variables and perhaps one option.
    const bool plain = argc == 1 || (argc == 2 && std::string_view(argv[1]) == "--allow-token");
    return plain && std::getenv("XDPH_WINDOW_SHARING_LIST");
}

int run(int argc, char** argv) {
    bool remember = false;
    for (int i = 1; i < argc; ++i) remember |= std::string_view(argv[i]) == "--allow-token";
    const bool hyprland = std::getenv("XDPH_WINDOW_SHARING_LIST") || std::getenv("XDPH_OUTPUT_SHARING_LIST");
    const Json question = {{"for", hyprland ? "hyprland" : "wlr"},
                           {"remember", remember ? "yes" : "no"},
                           {"windows", env("XDPH_WINDOW_SHARING_LIST")},
                           {"screens", env("XDPH_OUTPUT_SHARING_LIST")},
                           {"workspaces3", env("XDPH_WORKSPACE_SHARING_LIST_V3")},
                           {"workspaces2", env("XDPH_WORKSPACE_SHARING_LIST_V2")},
                           {"workspaces", env("XDPH_WORKSPACE_SHARING_LIST")}};
    // Titles are whatever programs make them.
    const std::string text = question.dump(-1, ' ', false, Json::error_handler_t::replace) + "\n";

    sockaddr_un to;
    const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd < 0 || !address(socketPath(), to) || connect(fd, reinterpret_cast<const sockaddr*>(&to), sizeof to) != 0) {
        if (fd >= 0) close(fd);
        std::fprintf(stderr, "newshell-share-picker: the shell is not running\n");
        // The portal's own picker, so that sharing works without the shell too.
        if (hyprland) {
            if (remember) execlp("hyprland-share-picker", "hyprland-share-picker", "--allow-token", nullptr);
            else execlp("hyprland-share-picker", "hyprland-share-picker", nullptr);
        }
        return EXIT_FAILURE;
    }
    for (std::size_t sent = 0; sent < text.size();) {
        const ssize_t n = send(fd, text.data() + sent, text.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) return EXIT_FAILURE;
        sent += static_cast<std::size_t>(n);
    }
    std::string answer;
    char buffer[4096];
    for (ssize_t n; (n = read(fd, buffer, sizeof buffer)) > 0;) answer.append(buffer, static_cast<std::size_t>(n));
    close(fd);
    if (answer.empty()) return EXIT_FAILURE;
    std::printf("%s\n", answer.c_str());
    return EXIT_SUCCESS;
}

// ---- The shell's end ------------------------------------------------------------------------------

Server::Server() : path_(socketPath()) {
    sockaddr_un at;
    if (!address(path_, at)) return;
    // One that nobody listens on any more is left over; a shell that is running keeps its own.
    const int probe = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    const bool taken = probe >= 0 && connect(probe, reinterpret_cast<const sockaddr*>(&at), sizeof at) == 0;
    if (probe >= 0) close(probe);
    if (taken) {
        path_.clear();
        return;
    }
    unlink(path_.c_str());
    listener_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    const mode_t before = umask(0177);
    const bool ok = listener_ >= 0 && bind(listener_, reinterpret_cast<const sockaddr*>(&at), sizeof at) == 0 && listen(listener_, 4) == 0;
    umask(before);
    if (ok) return;
    std::fprintf(stderr, "share picker: cannot listen on %s: %s\n", path_.c_str(), std::strerror(errno));
    if (listener_ >= 0) close(listener_);
    listener_ = -1;
    path_.clear();
}

Server::~Server() {
    drop();
    if (listener_ >= 0) close(listener_);
    if (!path_.empty()) unlink(path_.c_str());
}

void Server::drop() {
    if (client_ >= 0) close(client_);
    client_ = -1;
    asked_ = false;
    read_.clear();
}

std::optional<Request> Server::process() {
    if (listener_ >= 0) {
        for (int fd; (fd = accept4(listener_, nullptr, nullptr, SOCK_CLOEXEC | SOCK_NONBLOCK)) >= 0;) {
            if (client_ < 0) client_ = fd;
            else close(fd);  // one is being answered
        }
    }
    if (client_ < 0) return std::nullopt;
    char buffer[16384];
    for (;;) {
        const ssize_t n = read(client_, buffer, sizeof buffer);
        if (n > 0) {
            if (!asked_) read_.append(buffer, static_cast<std::size_t>(n));
            if (read_.size() <= std::size_t{4} << 20) continue;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
            break;
        }
        drop();  // it went away, or talks nonsense
        return std::nullopt;
    }
    if (asked_ || read_.empty() || read_.back() != '\n') return std::nullopt;
    asked_ = true;
    return parse(std::exchange(read_, {}));
}

void Server::answer(const std::string& text) {
    if (client_ >= 0 && !text.empty())
        if (send(client_, text.data(), text.size(), MSG_NOSIGNAL) < 0) std::fprintf(stderr, "share picker: %s\n", std::strerror(errno));
    drop();
}

}  // namespace share

// ---- The dialog -------------------------------------------------------------------------------------

namespace {

constexpr float cardPad = 24, headHeight = 84, tabsHeight = 44, footHeight = 76, tileGap = 12, tileText = 52;

TextStyle words(int weight, theme::Color color, float size = theme::textMd) { return {theme::fontText, size, weight, color}; }
TextStyle glyph(theme::Color color, float size) { return {theme::fontIcon, size, 400, color, true}; }

struct TabInfo {
    const char* name;
    const char* glyph;
    const char* empty;
};
constexpr TabInfo tabInfo[] = {{"Windows", "\U000F05AF", "No windows are open"},
                               {"Screens", "\U000F0379", "No screens"},
                               {"Workspaces", "\U000F0570", "No workspaces"},
                               {"Area", "\U000F0489", ""}};

}  // namespace

SharePicker::SharePicker(App& app, wl_output* output, std::string outputName, share::Request request,
                         std::map<std::string, std::shared_ptr<const Image>> screens)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-share"), outputName_(std::move(outputName)),
      resting_(app, outputName_), request_(std::move(request)), screens_(std::move(screens)), remember_(request_.remember) {
    if (request_.screens.empty())
        for (const auto& [handle, name] : app_.outputHandles()) request_.screens.push_back(name);
    if (app_.wm()) {
        clients_ = app_.wm()->clients(true);
        geometry_ = app_.wm()->screens();
    }
    const bool pictures = app_.captureWindows();
    for (share::Request::Window& window : request_.windows) {
        // An older portal leaves the address out: the class and the title tell most windows apart.
        const auto client = std::ranges::find_if(clients_, [&](const WindowManager::Client& c) {
            return window.address.empty() ? c.appId == window.appId && c.title == window.title : c.address == window.address;
        });
        const int pid = client != clients_.end() ? client->pid : 0;
        if (client != clients_.end()) window.address = client->address;
        icons_[window.id] = app_.bigAppIcon(window.appId, pid);
        if (pictures && !window.address.empty()) shots_[window.address];
    }
    if (!request_.workspaces.empty() && pictures)
        for (const WindowManager::Client& client : clients_) shots_[client.address];
    if (!request_.wlr) tabs_.push_back(Tab::Windows);
    tabs_.push_back(Tab::Screens);
    if (!request_.workspaces.empty()) tabs_.push_back(Tab::Workspaces);
    if (!request_.wlr) tabs_.push_back(Tab::Area);
    tab_ = request_.windows.empty() ? Tab::Screens : tabs_.front();
    selected_ = tab_ == Tab::Screens && request_.screens.size() == 1 ? 0 : -1;

    zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    present_.setTarget(1.0f);
    map();
    askForPictures();
}

void SharePicker::close() {
    if (!open_) return;
    open_ = false;
    present_.setTarget(0.0f);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    setInput({});
    requestRedraw();
}

void SharePicker::hide(bool hidden) {
    if (hidden == hidden_ || !open_) return;
    hidden_ = hidden;
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, hidden ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE
                                                                    : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    if (hidden) setInput({});
    else setInput({{0, 0, static_cast<float>(width_), static_cast<float>(height_)}});
    requestRedraw();
}

int SharePicker::count() const {
    switch (tab_) {
        case Tab::Windows: return static_cast<int>(request_.windows.size());
        case Tab::Screens: return static_cast<int>(request_.screens.size());
        case Tab::Workspaces: return static_cast<int>(request_.workspaces.size());
        case Tab::Area: return 0;
    }
    return 0;
}

// Few things get bigger pictures.
int SharePicker::columns() const { return tab_ == Tab::Windows || count() > 4 ? 3 : 2; }

void SharePicker::show(Tab tab) {
    if (tab == tab_) return;
    tab_ = tab;
    selected_ = count() == 1 ? 0 : -1;
    scroll_.jump(0);
    scroll_.setTarget(0);
    askForPictures();
    requestRedraw();
}

void SharePicker::choose(int item) {
    if (item < 0 || item >= count()) return;
    const auto now = Clock::now();
    // The second click of a double one shares.
    if (item == selected_ && now - lastClick_ < 400ms) {
        share();
        return;
    }
    selected_ = item;
    lastClick_ = now;
    requestRedraw();
}

void SharePicker::share() {
    if (!open_ || answer_) return;
    if (tab_ == Tab::Area) {
        wantsArea_ = true;
        return;
    }
    if (selected_ < 0 || selected_ >= count()) return;
    const auto at = static_cast<std::size_t>(selected_);
    if (request_.wlr) {
        answer_ = "Monitor: " + request_.screens[at];
    } else {
        const std::string head = std::string("[SELECTION]") + (remember_ ? "r/" : "/");
        if (tab_ == Tab::Windows) answer_ = head + "window:" + request_.windows[at].id;
        else if (tab_ == Tab::Screens) answer_ = head + "screen:" + request_.screens[at];
        else answer_ = head + request_.workspaces[at].id;
    }
    close();
}

void SharePicker::area(const std::string& monitor, int x, int y, int width, int height) {
    if (!open_ || answer_) return;
    answer_ = std::format("[SELECTION]{}region:{}@{},{},{},{}", remember_ ? "r/" : "/", monitor, x, y, width, height);
    close();
}

void SharePicker::decline() {
    if (!open_ || answer_) return;
    answer_ = "";
    close();
}

// ---- The windows' pictures --------------------------------------------------------------------------

// The windows in view, as often as the compositor answers when their pictures stay on the GPU.
void SharePicker::askForPictures() {
    WindowCapture* captures = app_.windowCapture();
    if (!open_ || hidden_ || !captures || (tab_ != Tab::Windows && tab_ != Tab::Workspaces)) return;
    const auto now = Clock::now();
    const auto interval = captures->gpu() ? 16ms : 100ms;
    const int edge = static_cast<int>(std::max(280.0f, grid_.width / static_cast<float>(columns())) * static_cast<float>(scale120_) / 120.0f);
    while (!captures->busy()) {
        // The one that waited longest, so that none stands still.
        Shot* next = nullptr;
        const std::string* address = nullptr;
        for (const std::string& name : seen_) {
            const auto found = shots_.find(name);
            if (found == shots_.end()) continue;
            Shot& shot = found->second;
            if (shot.waiting || shot.failures >= 3 || now < shot.asked + interval || (next && next->asked <= shot.asked)) continue;
            next = &shot;
            address = &name;
        }
        if (!next) return;
        next->waiting = true;
        next->asked = now;
        captures->request(*address, edge);
    }
}

void SharePicker::capturesArrived(const std::vector<WindowCapture::Result>& results) {
    bool any = false;
    for (const WindowCapture::Result& result : results) {
        const auto found = shots_.find(result.address);
        if (found == shots_.end()) continue;
        found->second.waiting = false;
        if (!result.image) {
            ++found->second.failures;
            continue;
        }
        found->second.failures = 0;
        found->second.image = result.image;
        if (result.width > 0 && result.height > 0) found->second.aspect = static_cast<float>(result.width) / static_cast<float>(result.height);
        any = true;
    }
    if (any) requestRedraw();
}

int SharePicker::timeout() const {
    if (answer_ || wantsArea_ || finished()) return 0;
    if (!open_ || hidden_ || (tab_ != Tab::Windows && tab_ != Tab::Workspaces)) return -1;
    const WindowCapture* captures = app_.windowCapture();
    if (!captures || captures->busy()) return -1;  // the next one to arrive wakes it up
    const auto interval = captures->gpu() ? 16ms : 100ms;
    int wait = -1;
    for (const std::string& address : seen_) {
        const auto found = shots_.find(address);
        if (found == shots_.end() || found->second.waiting || found->second.failures >= 3) continue;
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(found->second.asked + interval - Clock::now()).count();
        const int ms = static_cast<int>(std::max<std::int64_t>(1, left));
        wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

void SharePicker::tick() { askForPictures(); }

// ---- Input ----------------------------------------------------------------------------------------------

float SharePicker::maxScroll() const { return std::max(0.0f, contentHeight_ - grid_.height); }

void SharePicker::reveal() {
    if (selected_ < 0) return;
    const float top = static_cast<float>(selected_ / columns()) * (tileHeight_ + tileGap);
    float target = scroll_.target();
    if (top < target) target = top;
    if (top + tileHeight_ > target + grid_.height) target = top + tileHeight_ - grid_.height;
    scroll_.setTarget(std::clamp(target, 0.0f, maxScroll()));
}

void SharePicker::typed(const KeyPress& press) {
    if (!open_ || hidden_) return;
    const int all = count(), across = columns();
    const auto move = [&](int by) {
        if (!all) return;
        selected_ = selected_ < 0 ? 0 : std::clamp(selected_ + by, 0, all - 1);
        reveal();
    };
    switch (press.kind) {
        case KeyPress::Kind::Left: move(-1); break;
        case KeyPress::Kind::Right: move(1); break;
        case KeyPress::Kind::Up: move(-across); break;
        case KeyPress::Kind::Down: move(across); break;
        case KeyPress::Kind::Enter: share(); break;
        case KeyPress::Kind::Tab: {
            const auto at = std::ranges::find(tabs_, tab_) - tabs_.begin();
            const auto n = static_cast<std::ptrdiff_t>(tabs_.size());
            show(tabs_[static_cast<std::size_t>((at + (press.shift ? n - 1 : 1)) % n)]);
            break;
        }
        default: return;
    }
    requestRedraw();
}

bool SharePicker::pointerMoved(float x, float y) {
    if (resting_.settling())
        if (const auto real = resting_.ask()) std::tie(x, y) = *real;
    return LayerWindow::pointerMoved(x, y);
}

void SharePicker::pointerButton(bool pressed) {
    if (pressed) {
        if (const auto real = resting_.ask()) LayerWindow::pointerMoved(real->first, real->second);
        ui_.press();
    } else {
        const Control clicked = ui_.release();
        const int number = std::atoi(clicked.id.c_str());
        switch (clicked.kind) {
            case ControlKind::ShareTab: show(tabs_[static_cast<std::size_t>(std::clamp(number, 0, static_cast<int>(tabs_.size()) - 1))]); break;
            case ControlKind::ShareItem: choose(number); break;
            case ControlKind::ShareRemember: remember_ = !remember_; break;
            case ControlKind::ShareCancel: decline(); break;
            case ControlKind::ShareGo: share(); break;
            default: break;
        }
    }
    requestRedraw();
}

void SharePicker::pointerScrolled(int steps) {
    scroll_.setTarget(std::clamp(scroll_.target() + static_cast<float>(steps) * 80, 0.0f, maxScroll()));
    requestRedraw();
}

bool SharePicker::advance(float seconds) {
    present_.step(seconds);
    scroll_.step(seconds);
    return !present_.resting() || !scroll_.resting();
}

// ---- Drawing ----------------------------------------------------------------------------------------------

Scene SharePicker::layout(Renderer& renderer) {
    Scene scene;
    if (hidden_) return scene;
    const float alpha = std::clamp(present_.value(), 0.0f, 1.0f);
    const float w = static_cast<float>(width_), h = static_cast<float>(height_);
    const auto faded = [&](theme::Color color, float opacity = 1.0f) {
        color.a *= opacity * alpha;
        return color;
    };
    const auto shape = [&](const Rect& rect, const Radii& radii, theme::Color color) { scene.shapes.push_back({rect, radii, color}); };
    const auto label = [&](const Rect& box, std::string text, const TextStyle& style, bool left = false) {
        scene.labels.push_back({box, std::move(text), style, alpha, left});
    };
    const auto button = [&](const Rect& rect, const Radii& radii, const Control& control, theme::Color fill, theme::Color content) {
        const float amount = theme::hoverLayer * ui_.hoverAmount(control) + theme::pressLayer * ui_.pressAmount(control);
        shape(rect, radii, faded(theme::mix(fill, {content.r, content.g, content.b, fill.a}, std::clamp(amount, 0.0f, 1.0f))));
        scene.hits.push_back({rect, control});
    };
    shape({0, 0, w, h}, 0.0f, {0, 0, 0, 0.55f * alpha});
    scene.hits.push_back({{0, 0, w, h}, {ControlKind::Panel}});

    const float cardWidth = std::min(900.0f, w - 32), cardHeight = std::min(660.0f, h - 32);
    const Rect card{std::round((w - cardWidth) / 2), std::round((h - cardHeight) / 2 + (1 - present_.value()) * 24), cardWidth, cardHeight};
    shape({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeXl + 1, faded(theme::outlineVariant));
    shape(card, theme::shapeXl, faded(theme::surfaceContainer));
    const float left = card.x + cardPad, inner = card.width - 2 * cardPad;

    // The question.
    shape({left, card.y + 22, 44, 44}, 16, faded(theme::primaryContainer));
    label({left, card.y + 22, 44, 44}, "\U000F1483", glyph(theme::onPrimaryContainer, 22));
    label({left + 58, card.y + 20, inner - 58, 26}, "Share your screen", words(theme::weightBold, theme::onSurface, 20), true);
    label({left + 58, card.y + 46, inner - 58, 20}, "An app wants to see it. Choose what it gets", words(theme::weightText, theme::onSurfaceVariant), true);

    // The kinds, as connected buttons.
    const float tabWidth = (inner - 2 * static_cast<float>(tabs_.size() - 1)) / static_cast<float>(tabs_.size());
    for (std::size_t i = 0; i < tabs_.size(); ++i) {
        const bool on = tabs_[i] == tab_;
        const TabInfo& info = tabInfo[static_cast<int>(tabs_[i])];
        const Rect rect{left + static_cast<float>(i) * (tabWidth + 2), card.y + headHeight, tabWidth, tabsHeight - 4};
        const float ends = 20, between = on ? 20 : 6;
        const float a = i == 0 ? ends : between, z = i + 1 == tabs_.size() ? ends : between;
        const theme::Color content = on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        button(rect, Radii{a, z, z, a}, {ControlKind::ShareTab, std::to_string(i)}, on ? theme::secondaryContainer : theme::surfaceContainerHighest, content);
        const TextStyle style = words(theme::weightBold, content);
        const float textWidth = renderer.textWidth(info.name, style) + 2, both = textWidth + 26;
        const float x = rect.x + (rect.width - both) / 2;
        label({x, rect.y, 20, rect.height}, info.glyph, glyph(content, 16));
        label({x + 26, rect.y, textWidth, rect.height}, info.name, style, true);
    }

    // What there is of that kind.
    grid_ = {left, card.y + headHeight + tabsHeight + 12, inner, card.height - headHeight - tabsHeight - 12 - footHeight};
    scene.listClip = grid_;
    seen_.clear();
    if (tab_ == Tab::Area) {
        const float y = grid_.y + grid_.height / 2 - 92;
        shape(grid_, theme::shapeLg, faded(theme::surfaceContainerLow));
        shape({left + inner / 2 - 36, y, 72, 72}, 24, faded(theme::surfaceContainerHighest));
        label({left + inner / 2 - 36, y, 72, 72}, "\U000F0489", glyph(theme::primary, 34));
        label({left, y + 86, inner, 26}, "Share a part of a screen", words(theme::weightBold, theme::onSurface, theme::textLg));
        label({left, y + 114, inner, 20}, "Drag over it, on any monitor. Everything that shows up there is shared", words(theme::weightText, theme::onSurfaceVariant));
        contentHeight_ = 0;
    } else {
        const int all = count(), across = columns();
        const float tileWidth = (inner - tileGap * static_cast<float>(across - 1)) / static_cast<float>(across);
        const float shotHeight = std::round((tileWidth - 16) * 0.5625f);
        tileHeight_ = shotHeight + 8 + tileText;
        contentHeight_ = static_cast<float>((all + across - 1) / across) * (tileHeight_ + tileGap) - tileGap;
        if (all == 0) {
            const TabInfo& info = tabInfo[static_cast<int>(tab_)];
            label({left, grid_.y + grid_.height / 2 - 50, inner, 44}, info.glyph, glyph(theme::outline, 34));
            label({left, grid_.y + grid_.height / 2, inner, 22}, info.empty, words(theme::weightText, theme::onSurfaceVariant));
        }
        for (int i = 0; i < all; ++i) {
            const auto at = static_cast<std::size_t>(i);
            const Rect tile{left + static_cast<float>(i % across) * (tileWidth + tileGap),
                            grid_.y + static_cast<float>(i / across) * (tileHeight_ + tileGap) - scroll_.value(), tileWidth, tileHeight_};
            if (tile.y + tile.height < grid_.y || tile.y > grid_.y + grid_.height) continue;
            const Control control{ControlKind::ShareItem, std::to_string(i)};
            const bool on = i == selected_;
            const float amount = theme::hoverLayer * ui_.hoverAmount(control) + theme::pressLayer * ui_.pressAmount(control);
            const auto fill = [&](const Rect& rect, float radius, theme::Color color) { scene.list.shapes.push_back({rect, radius, color}); };
            if (on) fill(tile, theme::shapeLg, faded(theme::primary));
            const Rect body = on ? Rect{tile.x + 2, tile.y + 2, tile.width - 4, tile.height - 4} : tile;
            fill(body, on ? theme::shapeLg - 2 : theme::shapeLg, faded(theme::mix(on ? theme::primaryContainer : theme::surfaceContainerHigh, theme::onSurface, std::clamp(amount, 0.0f, 1.0f))));
            const Rect shot{tile.x + 8, tile.y + 8, tile.width - 16, shotHeight};
            fill(shot, theme::shapeMd, faded(theme::surface));
            const auto picture = [&](const Rect& box, const std::shared_ptr<const Image>& image, float radius, float opacity = 1.0f, bool cover = false) {
                if (image) scene.list.pictures.push_back({box, radius, image, alpha * opacity, cover});
            };
            // A picture of this shape, whole in the box.
            const auto shaped = [](const Rect& box, float aspect) {
                const float width = std::min(box.width, box.height * aspect), height = width / aspect;
                return Rect{box.x + (box.width - width) / 2, box.y + (box.height - height) / 2, width, height};
            };
            std::string title, about;
            std::shared_ptr<const Image> icon;
            const char* symbol = "";
            if (tab_ == Tab::Windows) {
                const share::Request::Window& window = request_.windows[at];
                title = window.title.empty() ? window.appId : window.title;
                about = window.appId;
                icon = icons_[window.id];
                symbol = "\U000F05AF";
                const auto found = shots_.find(window.address);
                seen_.insert(window.address);
                if (found != shots_.end() && found->second.image) picture(shaped({shot.x + 4, shot.y + 4, shot.width - 8, shot.height - 8}, found->second.aspect), found->second.image, 6);
                else if (icon) picture(fitted({shot.x + shot.width / 2 - 28, shot.y + shot.height / 2 - 28, 56, 56}, *icon), icon, 0);
            } else if (tab_ == Tab::Screens) {
                const std::string& name = request_.screens[at];
                title = name;
                symbol = "\U000F0379";
                const auto place = std::ranges::find(geometry_, name, &WindowManager::Screen::name);
                if (place != geometry_.end()) about = std::format("{} \u00d7 {}{}", place->width, place->height, place->focused && request_.screens.size() > 1 ? "  \u00b7  this one" : "");
                const auto found = screens_.find(name);
                if (found != screens_.end() && found->second) {
                    const Image& image = *found->second;
                    picture(shaped({shot.x + 4, shot.y + 4, shot.width - 8, shot.height - 8},
                                   static_cast<float>(image.size) / static_cast<float>(image.height > 0 ? image.height : image.size)), found->second, 6);
                }
            } else {
                const share::Request::Workspace& workspace = request_.workspaces[at];
                title = share::digits(workspace.name) ? "Workspace " + workspace.name : workspace.name;
                symbol = "\U000F0570";
                // The windows in it, where they lie on their monitor.
                std::string monitor = workspace.output;
                int windows = 0;
                for (const auto& client : clients_)
                    if (client.workspace == workspace.name) {
                        ++windows;
                        if (monitor.empty()) monitor = client.monitor;
                    }
                about = (windows ? std::to_string(windows) + (windows == 1 ? " window" : " windows") : std::string("Empty")) +
                        (monitor.empty() || request_.screens.size() < 2 ? "" : "  \u00b7  " + monitor);
                const auto place = std::ranges::find(geometry_, monitor, &WindowManager::Screen::name);
                if (place != geometry_.end() && place->width > 0 && place->height > 0) {
                    const Rect desk = shaped({shot.x + 4, shot.y + 4, shot.width - 8, shot.height - 8}, static_cast<float>(place->width) / static_cast<float>(place->height));
                    const float scale = desk.width / static_cast<float>(place->width);
                    fill(desk, 6, faded(theme::surfaceContainerHigh));
                    for (const bool floating : {false, true})
                        for (const auto& client : clients_) {
                            if (client.workspace != workspace.name || client.floating != floating || !client.placed) continue;
                            const float x = desk.x + static_cast<float>(client.x - place->x) * scale, y = desk.y + static_cast<float>(client.y - place->y) * scale;
                            const Rect box{std::max(x, desk.x), std::max(y, desk.y), 0, 0};
                            const Rect cut{box.x, box.y, std::min(x + static_cast<float>(client.width) * scale, desk.x + desk.width) - box.x,
                                           std::min(y + static_cast<float>(client.height) * scale, desk.y + desk.height) - box.y};
                            if (cut.width < 2 || cut.height < 2) continue;
                            const auto found = shots_.find(client.address);
                            seen_.insert(client.address);
                            if (found != shots_.end() && found->second.image) picture(cut, found->second.image, 3, 1, true);
                            else fill(cut, 3, faded(theme::outlineVariant));
                        }
                }
            }
            const float textY = shot.y + shot.height + 6;
            const Rect iconBox{tile.x + 14, textY + 6, 28, 28};
            if (icon) picture(fitted(iconBox, *icon), icon, 0);
            else scene.list.labels.push_back({iconBox, symbol, glyph(on ? theme::onPrimaryContainer : theme::primary, 20), alpha});
            const float textX = tile.x + 52, textWidth = tile.width - 64;
            const theme::Color ink = on ? theme::onPrimaryContainer : theme::onSurface;
            scene.list.labels.push_back({{textX, textY + (about.empty() ? 11.0f : 2.0f), textWidth, 19}, title, words(theme::weightBold, ink), alpha, true});
            if (!about.empty()) scene.list.labels.push_back({{textX, textY + 21, textWidth, 17}, about, words(theme::weightText, on ? ink : theme::onSurfaceVariant, theme::textSm), alpha, true});
            const float top = std::max(tile.y, grid_.y), bottom = std::min(tile.y + tile.height, grid_.y + grid_.height);
            if (bottom > top) scene.hits.push_back({{tile.x, top, tile.width, bottom - top}, control});
        }
    }

    // Below: whether the app may come back, and the answer.
    const float footY = card.y + card.height - footHeight + 16;
    if (!request_.wlr) {
        const Control control{ControlKind::ShareRemember};
        const Rect row{left - 8, footY, std::min(inner - 250, 380.0f), 44};
        const float amount = theme::hoverLayer * ui_.hoverAmount(control) + theme::pressLayer * ui_.pressAmount(control);
        if (amount > 0.004f) shape(row, 22, faded(theme::onSurface, amount));
        scene.hits.push_back({row, control});
        const Rect track{row.x + 8, row.y + 9, 44, 26};
        shape(track, 13, faded(remember_ ? theme::primary : theme::outline));
        if (!remember_) shape({track.x + 2, track.y + 2, track.width - 4, track.height - 4}, 11, faded(theme::surfaceContainerHighest));
        const float knob = remember_ ? 20 : 14;
        shape({remember_ ? track.x + track.width - 3 - knob : track.x + 6, track.y + (track.height - knob) / 2, knob, knob}, knob / 2, faded(remember_ ? theme::onPrimary : theme::outline));
        label({track.x + 56, row.y, row.width - 72, row.height}, "Let it share this again without asking", words(theme::weightText, theme::onSurface), true);
    }
    const bool ready = tab_ == Tab::Area || selected_ >= 0;
    const Control no{ControlKind::ShareCancel}, yes{ControlKind::ShareGo};
    const float goWidth = tab_ == Tab::Area ? 150 : 110;
    const Rect go{card.x + card.width - cardPad - goWidth, footY, goWidth, 44}, stop{go.x - 118, footY, 110, 44};
    button(stop, 22, no, theme::surfaceContainerHighest, theme::onSurface);
    label(stop, "Cancel", words(theme::weightBold, theme::onSurface, 14));
    if (ready) button(go, 22, yes, theme::primary, theme::onPrimary);
    else shape(go, 22, faded(theme::surfaceContainerHighest, 0.6f));
    label(go, tab_ == Tab::Area ? "Draw the area" : "Share", words(theme::weightBold, ready ? theme::onPrimary : theme::outline, 14));
    return scene;
}

// ---- Drawing an area ---------------------------------------------------------------------------------------

ShareArea::ShareArea(App& app, wl_output* output, std::string outputName)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-share-area"), outputName_(std::move(outputName)) {
    zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    map();
}

void ShareArea::accept() {
    if (!usable()) return;
    const int x = static_cast<int>(std::lround(area_.x)), y = static_cast<int>(std::lround(area_.y));
    result_ = Result{x, y, std::min(static_cast<int>(std::lround(area_.width)), width_ - x), std::min(static_cast<int>(std::lround(area_.height)), height_ - y)};
}

void ShareArea::typed(const KeyPress& press) {
    if (press.kind == KeyPress::Kind::Enter) accept();
}

bool ShareArea::pointerMoved(float x, float y) {
    x = std::clamp(x, 0.0f, static_cast<float>(width_));
    y = std::clamp(y, 0.0f, static_cast<float>(height_));
    if (!drawing_) return LayerWindow::pointerMoved(x, y);
    pointer_ = {x, y};
    area_ = {std::min(x, from_.first), std::min(y, from_.second), std::abs(x - from_.first), std::abs(y - from_.second)};
    requestRedraw();
    return false;
}

void ShareArea::pointerButton(bool pressed) {
    if (pressed) {
        ui_.press();
        if (pointer_ && ui_.hovered().kind == ControlKind::None) {
            drawing_ = true;
            from_ = *pointer_;
            area_ = {};
        }
    } else {
        const Control clicked = ui_.release();
        if (drawing_) {
            drawing_ = false;
            if (!usable()) area_ = {};
        } else if (clicked.kind == ControlKind::ShareGo) {
            accept();
        } else if (clicked.kind == ControlKind::ShareCancel) {
            cancelled_ = true;
        }
    }
    requestRedraw();
}

Scene ShareArea::layout(Renderer& renderer) {
    Scene scene;
    const float w = static_cast<float>(width_), h = static_cast<float>(height_);
    const theme::Color dim{0, 0, 0, 0.5f};
    const Rect a = area_;
    const auto shape = [&](const Rect& rect, float radius, theme::Color color) {
        if (rect.width > 0 && rect.height > 0) scene.shapes.push_back({rect, radius, color});
    };
    if (a.width < 1 || a.height < 1) {
        shape({0, 0, w, h}, 0, dim);
    } else {
        shape({0, 0, w, a.y}, 0, dim);
        shape({0, a.y + a.height, w, h - a.y - a.height}, 0, dim);
        shape({0, a.y, a.x, a.height}, 0, dim);
        shape({a.x + a.width, a.y, w - a.x - a.width, a.height}, 0, dim);
        for (const Rect& edge : {Rect{a.x - 2, a.y - 2, a.width + 4, 2}, Rect{a.x - 2, a.y + a.height, a.width + 4, 2},
                                 Rect{a.x - 2, a.y, 2, a.height}, Rect{a.x + a.width, a.y, 2, a.height}})
            shape(edge, 0, theme::primary);
    }
    // The hint, or once there is an area its size and the answer under it.
    const bool done = usable() && !drawing_;
    const std::string text = a.width < 1 ? "Drag over what to share  \u00b7  Esc goes back" : std::format("{} \u00d7 {}", std::lround(a.width), std::lround(a.height));
    const TextStyle style = words(theme::weightBold, theme::onSurface, 14);
    const float textWidth = renderer.textWidth(text, style) + 4;
    const float width = textWidth + 36 + (done ? 216 : 0), height = 52;
    float x = (w - width) / 2, y = h / 2 - height / 2;
    if (a.width >= 1) {
        x = std::clamp(a.x + (a.width - width) / 2, 12.0f, std::max(12.0f, w - width - 12));
        y = a.y + a.height + 14;
        if (y + height > h - 12) y = a.y - height - 14;
        if (y < 12) y = a.y + a.height - height - 14;
    }
    shape({x - 1, y - 1, width + 2, height + 2}, height / 2 + 1, theme::outlineVariant);
    shape({x, y, width, height}, height / 2, theme::surfaceContainerHigh);
    scene.labels.push_back({{x + 18, y, textWidth, height}, text, style, 1, true});
    if (done) {
        scene.hits.push_back({{x, y, width, height}, {ControlKind::Panel}});
        const auto button = [&](float at, float wide, ControlKind kind, const char* name, theme::Color fill, theme::Color content) {
            const Control control{kind};
            const Rect rect{at, y + 6, wide, height - 12};
            const float amount = std::clamp(theme::hoverLayer * ui_.hoverAmount(control) + theme::pressLayer * ui_.pressAmount(control), 0.0f, 1.0f);
            shape(rect, rect.height / 2, theme::mix(fill, content, amount));
            scene.labels.push_back({rect, name, words(theme::weightBold, content), 1});
            scene.hits.push_back({rect, control});
        };
        button(x + textWidth + 30, 96, ControlKind::ShareCancel, "Back", theme::surfaceContainerHighest, theme::onSurface);
        button(x + textWidth + 132, 108, ControlKind::ShareGo, "Share", theme::primary, theme::onPrimary);
    }
    return scene;
}
