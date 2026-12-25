#include "overview.hpp"

#include <wayland-egl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <sstream>
#include <stdexcept>

#include "app.hpp"
#include "settings.hpp"

namespace {

using namespace std::chrono_literals;

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

// How far the pointer must move with the button down before a click becomes a drag.
constexpr float dragDistance = 12;

}  // namespace

Overview::Overview(App& app, wl_output* output, std::string outputName, std::shared_ptr<const Image> backdrop)
    : app_(app), outputName_(std::move(outputName)), backdrop_(std::move(backdrop)) {
    static const wl_surface_listener surfaceListener = {
        .enter = [](void*, wl_surface*, wl_output*) {},
        .leave = [](void*, wl_surface*, wl_output*) {},
        .preferred_buffer_scale = onPreferredBufferScale,
        .preferred_buffer_transform = [](void*, wl_surface*, std::uint32_t) {},
    };
    static const zwlr_layer_surface_v1_listener layerListener = {
        .configure = onConfigure,
        .closed = onClosed,
    };
    static const wp_fractional_scale_v1_listener fractionalListener = {
        .preferred_scale = onFractionalScale,
    };

    const Settings& settings = Settings::get();
    monitorOnly_ = settings.overviewMonitorOnly();
    live_ = settings.overviewLive();
    refresh();
    startingSelection();
    nextRefresh_ = Clock::now() + 750ms;
    present_.setTarget(1.0f);

    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }

    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(app_.layerShell(), surface_, output,
                                                          ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-overview");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(layerSurface_, 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_,
                                                     ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    wl_surface_commit(surface_);
}

Overview::~Overview() {
    if (WindowCapture* captures = app_.windowCapture()) captures->cancel();
    if (grab_) hyprland_focus_grab_v1_destroy(grab_);
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Overview::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Overview::close() {
    if (!open_) return;
    open_ = false;
    present_.setTarget(0.0f);
    if (grab_) {
        hyprland_focus_grab_v1_destroy(grab_);
        grab_ = nullptr;
    }
    // Gives the keyboard back at once, so a window can take the focus while this fades.
    zwlr_layer_surface_v1_set_keyboard_interactivity(layerSurface_,
                                                     ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    if (WindowCapture* captures = app_.windowCapture()) captures->cancel();
    dragging_ = false;
    requestRedraw();
}

void Overview::dismiss() {
    if (!open_) return;
    if (!query_.empty()) {
        query_.clear();
        caret_ = anchor_ = 0;
        spaceIndex_ = 0;
        startingSelection();
        requestRedraw();
        return;
    }
    close();
}

void Overview::cycle() {
    if (!open_) return;
    move(1);
    requestRedraw();
}

// ---- What is shown ------------------------------------------------------------------

bool Overview::hiddenNow(const Win& win) const { return win.gone || Clock::now() < win.closingUntil; }

int Overview::windowsOn(const std::string& workspace) const {
    int count = 0;
    for (const auto& [address, win] : wins_) {
        if (!hiddenNow(win) && win.client.workspace == workspace) ++count;
    }
    return count;
}

std::vector<WindowManager::Space> Overview::shownSpaces() const {
    std::vector<WindowManager::Space> list;
    for (const WindowManager::Space& space : spaces_) {
        if (monitorOnly_ && space.monitor != outputName_) continue;
        if (!space.active && windowsOn(space.name) == 0) continue;
        list.push_back(space);
    }
    return list;
}

std::vector<std::string> Overview::visible() const {
    std::vector<WindowManager::Space> spaces;
    const WindowManager::Space* only = nullptr;
    if (spaceIndex_ > 0) {
        spaces = shownSpaces();
        if (spaceIndex_ <= static_cast<int>(spaces.size())) only = &spaces[static_cast<std::size_t>(spaceIndex_ - 1)];
    }
    std::vector<std::string> words;
    {
        std::istringstream stream(lowered(query_));
        std::string word;
        while (stream >> word) words.push_back(word);
    }
    std::vector<std::string> list;
    for (const std::string& address : order_) {
        const auto found = wins_.find(address);
        if (found == wins_.end() || hiddenNow(found->second)) continue;
        const WindowManager::Client& client = found->second.client;
        if (monitorOnly_ && client.monitor != outputName_) continue;
        if (only && client.workspace != only->name) continue;
        if (!words.empty()) {
            const std::string haystack = lowered(client.title + " " + client.appId);
            if (!std::ranges::all_of(words, [&](const std::string& w) { return haystack.find(w) != std::string::npos; }))
                continue;
        }
        list.push_back(address);
    }
    return list;
}

OverviewGrid Overview::grid() const {
    return overviewGrid(static_cast<float>(width_), static_cast<float>(height_), static_cast<int>(visible().size()),
                        static_cast<float>(Settings::get().overviewCardWidth()), app_.atBottom());
}

void Overview::refresh() {
    WindowManager* hyprland = app_.wm();
    if (!hyprland) return;
    spaces_ = hyprland->spaces();
    screens_ = hyprland->screens();
    applyList(hyprland->clients(true));
    nextRefresh_ = Clock::now() + 750ms;
    if (quick_ > 0) {
        --quick_;
        nextRefresh_ = Clock::now() + 350ms;
    }
}

void Overview::applyList(std::vector<WindowManager::Client> clients) {
    std::ranges::stable_sort(clients, {}, [](const WindowManager::Client& c) { return c.focusOrder; });
    const auto signature = [&] {
        std::string text;
        for (const std::string& address : order_) {
            const auto found = wins_.find(address);
            if (found == wins_.end()) continue;
            const WindowManager::Client& c = found->second.client;
            text += address + '|' + c.title + '|' + c.workspace + '|' + c.monitor + '|' + std::to_string(c.x) + ',' +
                    std::to_string(c.y) + ',' + std::to_string(c.width) + ',' + std::to_string(c.height) +
                    (found->second.gone ? "g" : "") + ';';
        }
        return text;
    };
    const std::string before = signature();

    std::set<std::string> seen;
    std::vector<std::string> order;
    for (WindowManager::Client& client : clients) {
        const auto [found, inserted] = wins_.try_emplace(client.address);
        Win& win = found->second;
        if (inserted && !loaded_) win.present.jump(1.0f);
        if (!inserted && win.gone) win.present.setTarget(1.0f);
        win.gone = false;
        if (client.width > 0 && client.height > 0 && !win.shot)
            win.aspect = static_cast<float>(client.width) / static_cast<float>(client.height);
        seen.insert(client.address);
        order.push_back(client.address);
        win.client = std::move(client);
    }
    for (auto& [address, win] : wins_) {
        if (!seen.contains(address)) win.gone = true;
    }
    order_ = std::move(order);
    loaded_ = true;
    if (signature() != before) {
        fixSelection();
        requestRedraw();
    }
}

// ---- Selecting ----------------------------------------------------------------------

void Overview::select(const std::string& address, bool reveal) {
    if (address == selected_) {
        reveal_ |= reveal;
        return;
    }
    selected_ = address;
    reveal_ = reveal;
    requestRedraw();
}

void Overview::fixSelection() {
    const std::vector<std::string> list = visible();
    if (list.empty()) {
        selected_.clear();
        return;
    }
    if (std::ranges::find(list, selected_) != list.end()) return;
    selected_ = list[static_cast<std::size_t>(std::clamp(lastIndex_, 0, static_cast<int>(list.size()) - 1))];
    reveal_ = true;
}

// Like Alt+Tab: with everything shown, the window used before this one.
void Overview::startingSelection() {
    const std::vector<std::string> list = visible();
    if (list.empty()) {
        selected_.clear();
        return;
    }
    selected_ = spaceIndex_ == 0 && list.size() > 1 ? list[1] : list[0];
    lastIndex_ = spaceIndex_ == 0 && list.size() > 1 ? 1 : 0;
    reveal_ = true;
}

void Overview::move(int by) {
    const std::vector<std::string> list = visible();
    if (list.empty()) return;
    const auto found = std::ranges::find(list, selected_);
    const int at = found == list.end() ? 0 : static_cast<int>(found - list.begin());
    const int count = static_cast<int>(list.size());
    select(list[static_cast<std::size_t>(((at + by) % count + count) % count)]);
}

void Overview::moveRow(int rows) {
    const std::vector<std::string> list = visible();
    if (list.empty()) return;
    const auto found = std::ranges::find(list, selected_);
    const int at = found == list.end() ? 0 : static_cast<int>(found - list.begin());
    const int target = std::clamp(at + rows * grid().columns, 0, static_cast<int>(list.size()) - 1);
    select(list[static_cast<std::size_t>(target)]);
}

void Overview::pickSpace(int index) {
    const int count = static_cast<int>(shownSpaces().size());
    spaceIndex_ = std::clamp(index, 0, count);
    startingSelection();
    requestRedraw();
}

void Overview::toggleMonitorOnly() {
    monitorOnly_ = !monitorOnly_;
    spaceIndex_ = 0;
    startingSelection();
    requestRedraw();
}

// ---- Doing things -------------------------------------------------------------------

void Overview::scheduleRefresh(std::chrono::milliseconds in) {
    nextRefresh_ = std::min(nextRefresh_, Clock::now() + in);
    quick_ = 2;
}

void Overview::activateWindow(const std::string& address) {
    if (!wins_.contains(address)) return;
    // Focused once this is gone: while it holds the keyboard the focus would go back to the
    // window you came from.
    pendingFocus_ = address;
    focusAt_ = Clock::now() + 80ms;
    close();
}

void Overview::closeWindow(const std::string& address) {
    const auto found = wins_.find(address);
    if (found == wins_.end() || !app_.wm()) return;
    const std::vector<std::string> before = visible();
    const auto at = std::ranges::find(before, address);
    lastIndex_ = at == before.end() ? lastIndex_ : static_cast<int>(at - before.begin());
    app_.wm()->closeClient(address);
    // Gone from the list at once; the compositor catches up a moment later, and a window that
    // does not close (an unsaved file) is back after a few seconds.
    found->second.closingUntil = Clock::now() + 2500ms;
    fixSelection();
    scheduleRefresh(150ms);
    requestRedraw();
}

void Overview::moveWindow(const std::string& address, int tile) {
    const auto found = wins_.find(address);
    const std::vector<WindowManager::Space> spaces = shownSpaces();
    if (found == wins_.end() || tile < 1 || tile > static_cast<int>(spaces.size()) || !app_.wm()) return;
    const WindowManager::Space& target = spaces[static_cast<std::size_t>(tile - 1)];
    Win& win = found->second;
    if (win.client.workspace == target.name) return;
    const std::vector<std::string> before = visible();
    const auto at = std::ranges::find(before, address);
    lastIndex_ = at == before.end() ? lastIndex_ : static_cast<int>(at - before.begin());
    if (!app_.wm()->moveClient(address, target.selector)) return;
    win.client.workspace = target.name;
    win.client.monitor = target.monitor;
    fixSelection();
    scheduleRefresh(150ms);
    requestRedraw();
}

void Overview::activate(const Control& clicked) {
    switch (clicked.kind) {
        case ControlKind::OverviewCard: activateWindow(clicked.id); break;
        case ControlKind::OverviewClose: closeWindow(clicked.id); break;
        case ControlKind::OverviewSpace: pickSpace(std::atoi(clicked.id.c_str())); break;
        case ControlKind::OverviewChip: toggleMonitorOnly(); break;
        default: break;
    }
}

void Overview::typed(const KeyPress& press) {
    if (!open_) return;
    caret_ = std::min(caret_, query_.size());
    anchor_ = std::min(anchor_, query_.size());
    const auto previous = [&](std::size_t at) {
        while (at > 0 && (static_cast<unsigned char>(query_[--at]) & 0xc0) == 0x80) {}
        return at;
    };
    const auto next = [&](std::size_t at) {
        if (at < query_.size()) ++at;
        while (at < query_.size() && (static_cast<unsigned char>(query_[at]) & 0xc0) == 0x80) ++at;
        return at;
    };
    const auto blank = [&](std::size_t at) { return query_[at] == ' '; };
    const auto wordBefore = [&](std::size_t at) {
        while (at > 0 && blank(at - 1)) --at;
        while (at > 0 && !blank(at - 1)) --at;
        return at;
    };
    const auto wordAfter = [&](std::size_t at) {
        while (at < query_.size() && blank(at)) ++at;
        while (at < query_.size() && !blank(at)) ++at;
        return at;
    };
    const bool hasSelection = anchor_ != caret_;
    const std::size_t low = std::min(anchor_, caret_), high = std::max(anchor_, caret_);
    const auto dropSelection = [&] {
        if (anchor_ == caret_) return;
        query_.erase(low, high - low);
        caret_ = anchor_ = low;
    };
    const auto moveTo = [&](std::size_t to, bool extend) {
        caret_ = to;
        if (!extend) anchor_ = caret_;
    };
    // With something typed the arrows, Home and End are for the text; with nothing, for the windows.
    const bool editing = !query_.empty();
    bool changedQuery = false;
    switch (press.kind) {
        case KeyPress::Kind::Text:
            if (query_.size() - (high - low) + press.text.size() <= 64) {
                dropSelection();
                query_.insert(caret_, press.text);
                caret_ = anchor_ = caret_ + press.text.size();
                changedQuery = true;
            }
            break;
        case KeyPress::Kind::Backspace:
            if (hasSelection) {
                dropSelection();
                changedQuery = true;
            } else if (caret_ > 0) {
                const std::size_t from = press.ctrl ? wordBefore(caret_) : previous(caret_);
                query_.erase(from, caret_ - from);
                caret_ = anchor_ = from;
                changedQuery = true;
            }
            break;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                std::string pasted = input->clipboardText();
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos) pasted.resize(end);
                if (query_.size() - (high - low) + pasted.size() <= 64) {
                    dropSelection();
                    query_.insert(caret_, pasted);
                    caret_ = anchor_ = caret_ + pasted.size();
                    changedQuery = true;
                }
            }
            break;
        case KeyPress::Kind::SelectAll:
            anchor_ = 0;
            caret_ = query_.size();
            break;
        case KeyPress::Kind::Copy:
        case KeyPress::Kind::Cut:
            if (hasSelection) {
                launchCommand({"wl-copy", "--", query_.substr(low, high - low)});
                if (press.kind == KeyPress::Kind::Cut) {
                    dropSelection();
                    changedQuery = true;
                }
            }
            break;
        case KeyPress::Kind::Left:
        case KeyPress::Kind::Right: {
            if (!editing) {
                move(press.kind == KeyPress::Kind::Right ? 1 : -1);
                break;
            }
            const bool right = press.kind == KeyPress::Kind::Right;
            if (hasSelection && !press.shift && !press.ctrl) {
                moveTo(right ? high : low, false);  // the selection folds up at its edge
            } else if (press.ctrl) {
                moveTo(right ? wordAfter(caret_) : wordBefore(caret_), press.shift);
            } else {
                moveTo(right ? next(caret_) : previous(caret_), press.shift);
            }
            break;
        }
        case KeyPress::Kind::Tab: move(press.shift ? -1 : 1); break;
        case KeyPress::Kind::Up:
            if (press.ctrl) {
                pickSpace(spaceIndex_ - 1);
            } else {
                moveRow(-1);
            }
            break;
        case KeyPress::Kind::Down:
            if (press.ctrl) {
                pickSpace(spaceIndex_ + 1);
            } else {
                moveRow(1);
            }
            break;
        case KeyPress::Kind::PageUp: pickSpace(spaceIndex_ - 1); break;
        case KeyPress::Kind::PageDown: pickSpace(spaceIndex_ + 1); break;
        case KeyPress::Kind::Home:
            if (editing) {
                moveTo(0, press.shift);
            } else {
                const std::vector<std::string> list = visible();
                if (!list.empty()) select(list.front());
            }
            break;
        case KeyPress::Kind::End:
            if (editing) {
                moveTo(query_.size(), press.shift);
            } else {
                const std::vector<std::string> list = visible();
                if (!list.empty()) select(list.back());
            }
            break;
        case KeyPress::Kind::Enter:
            if (!selected_.empty()) activateWindow(selected_);
            break;
        case KeyPress::Kind::Delete:
            if (hasSelection) {
                dropSelection();
                changedQuery = true;
            } else if (editing) {
                if (caret_ < query_.size()) {
                    query_.erase(caret_, next(caret_) - caret_);
                    changedQuery = true;
                }
            } else if (!selected_.empty()) {
                closeWindow(selected_);
            }
            break;
        case KeyPress::Kind::Shortcut:
            if (press.text == "w" && !selected_.empty()) closeWindow(selected_);
            if (press.text == "m") toggleMonitorOnly();
            break;
        case KeyPress::Kind::Menu:
        case KeyPress::Kind::Rename:
        case KeyPress::Kind::Other: break;
    }
    if (changedQuery) {
        // A search looks through every workspace, and starts at the first match.
        spaceIndex_ = 0;
        const std::vector<std::string> list = visible();
        selected_ = list.empty() ? std::string{} : list.front();
        lastIndex_ = 0;
        reveal_ = true;
    }
    requestRedraw();
}

// ---- Pictures -----------------------------------------------------------------------

int Overview::pictureEdge() const {
    const float wanted = overviewGrid(static_cast<float>(width_), static_cast<float>(height_),
                                      static_cast<int>(visible().size()),
                                      static_cast<float>(Settings::get().overviewCardWidth()), app_.atBottom())
                             .cardWidth *
                         static_cast<float>(scale120_) / 120.0f;
    return static_cast<int>(std::clamp(wanted, 320.0f, 1280.0f));
}

void Overview::askForPictures() {
    WindowCapture* captures = app_.windowCapture();
    if (!captures || !open_) return;
    const std::vector<std::string> shown = visible();
    const std::set<std::string> inGrid(shown.begin(), shown.end());
    // Several at once: the compositor answers the ones asked for together in the same frame.
    while (!captures->busy()) {
        const auto now = Clock::now();
        std::string bestAddress;
        double bestScore = 0;
        int rank = 0;
        for (const std::string& address : order_) {
            const auto found = wins_.find(address);
            if (found == wins_.end()) continue;
            const Win& win = found->second;
            ++rank;
            if (hiddenNow(win) || win.failures >= 3) continue;
            double score;
            if (!win.everAsked) {
                score = 1000 + (address == selected_ ? 500 : 0) + (inGrid.contains(address) ? 100 : 0) - rank;
            } else if (live_) {
                // GPU buffers cost the shell almost nothing, so every window in view goes as fast as the
                // compositor answers; through memory each picture is expensive, so fewer.
                const bool cheap = captures->gpu();
                double interval = address == selected_ ? (cheap ? 8 : 33) : (inGrid.contains(address) ? (cheap ? 16 : 100) : 2000);
                if (win.failures > 0) interval = std::max(interval, 3000.0 * win.failures);
                const double elapsed =
                    static_cast<double>(std::chrono::duration_cast<std::chrono::milliseconds>(now - win.shotAt).count());
                score = elapsed / interval;
                if (score < 1) continue;
            } else {
                continue;
            }
            if (score > bestScore) {
                bestScore = score;
                bestAddress = address;
            }
        }
        if (bestAddress.empty()) return;
        Win& win = wins_[bestAddress];
        win.everAsked = true;
        win.shotAt = now;
        lastAsk_ = now;
        captures->request(bestAddress, pictureEdge());
    }
}

void Overview::capturesArrived(std::vector<WindowCapture::Result> results) {
    bool any = false;
    const auto now = Clock::now();
    for (WindowCapture::Result& result : results) {
        const auto found = wins_.find(result.address);
        if (found == wins_.end()) continue;
        Win& win = found->second;
        win.shotAt = now;
        if (!result.image) {
            ++win.failures;
            continue;
        }
        win.failures = 0;
        win.shot = std::move(result.image);
        if (result.width > 0 && result.height > 0)
            win.aspect = static_cast<float>(result.width) / static_cast<float>(result.height);
        any = true;
    }
    if (any && open_) requestRedraw();
}

int Overview::timeout() const {
    int wait = -1;
    const auto now = Clock::now();
    const auto soon = [&](Clock::time_point at) {
        const int ms = std::max(0, static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(at - now).count()));
        wait = wait < 0 ? ms : std::min(wait, ms);
    };
    if (open_) soon(nextRefresh_);
    if (focusPending()) soon(focusAt_);
    if (open_ && app_.windowCapture() && !app_.windowCapture()->busy()) {
        // Wake up when a window is due for a new picture; without live pictures only the first
        // ones matter, and those are asked for as soon as there is room.
        soon(lastAsk_ + 8ms);
        if (live_) soon(now + (app_.windowCapture()->gpu() ? 6ms : 25ms));
    }
    return wait;
}

void Overview::tick() {
    const auto now = Clock::now();
    if (focusPending() && !open_ && now >= focusAt_) {
        if (app_.wm()) app_.wm()->focusClient(pendingFocus_);
        pendingFocus_.clear();
    }
    if (!open_) return;
    if (now >= nextRefresh_) {
        if (dragging_) {
            nextRefresh_ = now + 250ms;  // the grid stays still under a window being carried
        } else {
            refresh();
        }
    }
    askForPictures();
}

// ---- Pointer ------------------------------------------------------------------------

bool Overview::pointerMoved(float x, float y) {
    pointer_ = Point{x, y};
    if (pressed_ && !pressedCard_.empty() && !dragging_ &&
        std::hypot(x - pressAt_.x, y - pressAt_.y) > dragDistance) {
        dragging_ = true;
        dragged_ = pressedCard_;
        select(dragged_, false);
    }
    const Control control = scene_.controlAt(x, y);
    if (dragging_) {
        dragAt_ = Point{x, y};
        int target = -1;
        if (control.kind == ControlKind::OverviewSpace) {
            const int index = std::atoi(control.id.c_str());
            if (index > 0) target = index;
        }
        if (target != dropIndex_) {
            if (target > 0) {
                dropIndex_ = target;
                drop_.jump(0.0f);
                drop_.setTarget(1.0f);
            } else {
                drop_.setTarget(0.0f);
            }
        }
        requestRedraw();
        return true;
    }
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    // The window under the pointer is the one the keys are on, once the pointer moves.
    if (control.kind == ControlKind::OverviewCard) select(control.id, false);
    requestRedraw();
    return true;
}

void Overview::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    requestRedraw();
}

void Overview::pointerButton(bool pressed) {
    if (!open_) return;
    if (pressed) {
        pressed_ = true;
        dragging_ = false;
        pressAt_ = pointer_.value_or(Point{0, 0});
        const Control under = ui_.hovered();
        pressedCard_ = under.kind == ControlKind::OverviewCard ? under.id : std::string{};
        pressedOnBackground_ = under.kind == ControlKind::None;
        ui_.press();
    } else {
        pressed_ = false;
        if (dragging_) {
            const std::string carried = dragged_;
            const int target = dropIndex_ > 0 && drop_.target() > 0.5f ? dropIndex_ : -1;
            dragging_ = false;
            dragged_.clear();
            dropIndex_ = -1;
            drop_.setTarget(0.0f);
            ui_.release();
            if (target > 0) moveWindow(carried, target);
        } else {
            const Control hovered = ui_.hovered();
            const Control clicked = ui_.release();
            if (clicked.kind != ControlKind::None) {
                activate(clicked);
            } else if (hovered.kind == ControlKind::None && pressedOnBackground_) {
                close();  // a click on the empty backdrop
            }
        }
        pressedCard_.clear();
    }
    requestRedraw();
}

void Overview::pointerMiddle() {
    if (!open_) return;
    const Control under = ui_.hovered();
    if (under.kind == ControlKind::OverviewCard || under.kind == ControlKind::OverviewClose) closeWindow(under.id);
}

void Overview::pointerScrolled(int steps) {
    if (!open_) return;
    const OverviewGrid g = grid();
    scrollTarget_ = std::clamp(scrollTarget_ + static_cast<float>(steps) * g.cardHeight * 0.45f, 0.0f, g.scrollRange());
    requestRedraw();
}

// ---- Drawing ------------------------------------------------------------------------

void Overview::advanceAnimations() {
    const auto now = Clock::now();
    if (animating_) {
        const float elapsed = std::chrono::duration<float>(now - lastFrame_).count();
        const float seconds = std::min(elapsed, 0.05f) * theme::motionSpeed;
        ui_.advance(seconds);
        present_.step(seconds);
        scroll_.step(seconds);
        drop_.step(seconds);
        for (auto& [address, win] : wins_) {
            win.present.step(seconds);
            win.selected.step(seconds);
            win.x.step(seconds);
            win.y.step(seconds);
        }
    }
    lastFrame_ = now;
}

OverviewState Overview::gather() {
    OverviewState state;
    const Settings& settings = Settings::get();
    state.present = present_.value();
    const std::vector<std::string> shown = visible();
    const OverviewGrid g = overviewGrid(static_cast<float>(width_), static_cast<float>(height_),
                                        static_cast<int>(shown.size()),
                                        static_cast<float>(settings.overviewCardWidth()), app_.atBottom());
    state.gridArea = g.area;
    state.titleHeight = g.titleHeight;
    state.stripY = g.stripY;
    state.query = query_;
    const auto widthTo = [&](std::size_t at) {
        return at == 0 ? 0.0f : app_.renderer().textWidth(query_.substr(0, std::min(at, query_.size())), overviewQueryStyle());
    };
    state.caretX = widthTo(caret_);
    state.selectFromX = widthTo(std::min(anchor_, caret_));
    state.selectToX = widthTo(std::max(anchor_, caret_));
    state.chip = app_.outputNames().size() >= 2;
    state.monitorOnly = monitorOnly_;
    if (shown.empty()) state.empty = query_.empty() ? "No windows" : "No matching windows";

    // The workspace strip.
    const std::vector<WindowManager::Space> spaces = shownSpaces();
    if (spaceIndex_ > static_cast<int>(spaces.size())) spaceIndex_ = 0;
    {
        OverviewTile all;
        all.label = "All workspaces";
        all.all = true;
        all.selected = spaceIndex_ == 0;
        state.tiles.push_back(std::move(all));
    }
    for (std::size_t i = 0; i < spaces.size(); ++i) {
        const WindowManager::Space& space = spaces[i];
        OverviewTile tile;
        tile.label = !space.title.empty() ? space.title : space.number > 0 ? "Workspace " + std::to_string(space.number) : space.name;
        tile.selected = spaceIndex_ == static_cast<int>(i) + 1;
        tile.windows = windowsOn(space.name);
        tile.drop = dropIndex_ == static_cast<int>(i) + 1 ? std::clamp(drop_.value(), 0.0f, 1.0f) : 0.0f;
        if (settings.overviewThumbnails() && tile.windows > 0) {
            const auto screen = std::ranges::find(screens_, space.monitor, &WindowManager::Screen::name);
            if (screen != screens_.end()) {
                tile.aspect = static_cast<float>(screen->width) / static_cast<float>(screen->height);
                // Windows without a place on screen (on niri, those of a workspace not shown) stand
                // side by side, like niri's columns.
                int unplaced = 0, column = 0;
                for (const auto& [address, win] : wins_)
                    if (!hiddenNow(win) && win.client.workspace == space.name && !win.client.placed) ++unplaced;
                // Back to front: the window used last is at the bottom.
                for (auto it = order_.rbegin(); it != order_.rend(); ++it) {
                    const auto found = wins_.find(*it);
                    if (found == wins_.end() || hiddenNow(found->second) || found->second.client.workspace != space.name)
                        continue;
                    const WindowManager::Client& c = found->second.client;
                    if (!c.placed) {
                        const float share = 1.0f / static_cast<float>(std::max(1, unplaced));
                        tile.minis.push_back({share * static_cast<float>(column++) + share * 0.04f, 0.06f, share * 0.92f, 0.88f,
                                              found->second.shot});
                        continue;
                    }
                    if (c.width <= 0 || c.height <= 0) continue;
                    tile.minis.push_back({static_cast<float>(c.x - screen->x) / static_cast<float>(screen->width),
                                          static_cast<float>(c.y - screen->y) / static_cast<float>(screen->height),
                                          static_cast<float>(c.width) / static_cast<float>(screen->width),
                                          static_cast<float>(c.height) / static_cast<float>(screen->height),
                                          found->second.shot});
                }
            }
        }
        state.tiles.push_back(std::move(tile));
    }
    if (dropIndex_ > 0 && !dragging_ && drop_.resting()) dropIndex_ = -1;

    // Scrolling: kept inside the rows, and moved to show the selected window after a key.
    const float range = g.scrollRange();
    const auto at = std::ranges::find(shown, selected_);
    if (at != shown.end()) lastIndex_ = static_cast<int>(at - shown.begin());
    if (reveal_ && at != shown.end()) {
        const float rowHeight = g.cardHeight + g.titleHeight + g.gap;
        const float top = static_cast<float>(lastIndex_ / g.columns) * rowHeight;
        const float bottom = top + g.cardHeight + g.titleHeight;
        if (top < scrollTarget_) scrollTarget_ = top;
        if (bottom > scrollTarget_ + g.area.height) scrollTarget_ = bottom - g.area.height;
    }
    reveal_ = false;
    scrollTarget_ = std::clamp(scrollTarget_, 0.0f, range);
    scroll_.setTarget(scrollTarget_);
    if (range <= 0 && scroll_.value() != 0.0f) scroll_.jump(0.0f);

    // The cards: each window glides to its place in the grid.
    std::set<std::string> inList(shown.begin(), shown.end());
    for (std::size_t i = 0; i < shown.size(); ++i) {
        Win& win = wins_[shown[i]];
        const Rect target = g.frame(static_cast<int>(i), 0);
        if (!win.placed || win.present.value() < 0.05f) {
            win.x.jump(target.x);
            win.y.jump(target.y);
            win.placed = true;
        }
        win.x.setTarget(target.x);
        win.y.setTarget(target.y);
        win.present.setTarget(1.0f);
    }
    for (auto it = wins_.begin(); it != wins_.end();) {
        Win& win = it->second;
        const bool inGrid = inList.contains(it->first);
        win.selected.setTarget(it->first == selected_ && inGrid ? 1.0f : 0.0f);
        if (!inGrid) win.present.setTarget(0.0f);
        if (win.gone && win.present.value() < 0.02f && win.present.target() == 0.0f) {
            it = wins_.erase(it);
            continue;
        }
        ++it;
    }
    const auto addCard = [&](const std::string& address, const Win& win) {
        OverviewCard card;
        card.address = address;
        card.title = win.client.title;
        card.appId = win.client.appId;
        card.frame = {win.x.value(), win.y.value() - scroll_.value(), g.cardWidth, g.cardHeight};
        card.present = win.present.value();
        card.selected = win.selected.value();
        card.aspect = win.aspect;
        card.shot = win.shot;
        card.icon = win.icon;
        card.dragged = dragging_ && address == dragged_;
        state.cards.push_back(std::move(card));
    };
    for (auto& [address, win] : wins_) {
        if (!win.iconLooked && inList.contains(address)) {
            win.iconLooked = true;
            win.icon = app_.appIcon(win.client.appId, win.client.pid);
        }
    }
    // Windows on their way out first, so those staying are drawn over them.
    for (const auto& [address, win] : wins_) {
        if (!inList.contains(address) && win.present.value() > 0.01f && win.placed) addCard(address, win);
    }
    for (const std::string& address : shown) addCard(address, wins_[address]);

    if (dragging_) {
        const auto found = wins_.find(dragged_);
        state.dragging = true;
        state.dragX = dragAt_.x;
        state.dragY = dragAt_.y;
        if (found != wins_.end()) {
            state.dragTitle = found->second.client.title.empty() ? found->second.client.appId : found->second.client.title;
            state.dragShot = found->second.shot;
            state.dragAspect = found->second.aspect;
        }
    }
    return state;
}

void Overview::draw() {
    if (width_ <= 0 || height_ <= 0) return;

    const int bufferWidth = static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    const int bufferHeight = static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);
    if (viewport_) {
        wp_viewport_set_destination(viewport_, width_, height_);
    } else {
        wl_surface_set_buffer_scale(surface_, static_cast<int>(scale120_ / 120));
    }
    if (!window_) {
        window_ = wl_egl_window_create(surface_, bufferWidth, bufferHeight);
        if (!window_) throw std::runtime_error("wl_egl_window_create failed");
        eglSurface_ = app_.egl().createSurface(window_);
    } else {
        wl_egl_window_resize(window_, bufferWidth, bufferHeight, 0, 0);
    }
    app_.egl().makeCurrent(eglSurface_);

    static const wl_callback_listener frameListener = {.done = onFrame};
    if (frame_) wl_callback_destroy(frame_);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    dirty_ = false;

    advanceAnimations();
    const OverviewState state = gather();
    scene_ = layoutOverview(static_cast<float>(width_), static_cast<float>(height_), state, ui_, app_.atBottom());
    syncGrab();
    if (pointer_ && !dragging_) {
        const Control under = scene_.controlAt(pointer_->x, pointer_->y);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    bool moving = ui_.moving() || !present_.resting() || !scroll_.resting() || !drop_.resting();
    for (const auto& [address, win] : wins_) {
        moving |= !win.present.resting() || !win.selected.resting() || !win.x.resting() || !win.y.resting();
    }
    animating_ = moving || dragging_;

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    const Rect whole{0, 0, static_cast<float>(width_), static_cast<float>(height_)};
    const float present = std::clamp(state.present, 0.0f, 1.0f);
    if (backdrop_) {
        renderer.picture(whole, 0.0f, *backdrop_, present, true);
        theme::Color shade = theme::surface;
        shade.a = 0.72f * present;
        renderer.roundedRect(whole, 0.0f, shade);
    } else {
        theme::Color shade = theme::surface;
        shade.a = 0.9f * present;
        renderer.roundedRect(whole, 0.0f, shade);
    }
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    // The windows, cut off at the edges of their room.
    renderer.clip(scene_.listClip);
    for (const Shape& shape : scene_.list.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.list.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.list.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    renderer.unclip();
    for (const Shape& shape : scene_.top.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Label& label : scene_.top.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    for (const Shape& shape : scene_.status.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.status.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.status.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void Overview::onGrabCleared(void* data, hyprland_focus_grab_v1* grab) {
    auto& overview = *static_cast<Overview*>(data);
    hyprland_focus_grab_v1_destroy(grab);
    overview.grab_ = nullptr;
    const bool onSurface = overview.pointer_.has_value();
    const bool fresh = Clock::now() - overview.grabStart_ < 400ms;
    if (onSurface || fresh || !overview.open_) return;
    overview.close();  // a click on another monitor
}

void Overview::syncGrab() {
    static const bool noGrab = std::getenv("NEWSHELL_NO_FOCUS_GRAB") != nullptr;
    if (!open_ || grab_ || grabTried_ || noGrab || !app_.focusGrabManager()) return;
    grabTried_ = true;
    grabStart_ = Clock::now();
    static const hyprland_focus_grab_v1_listener grabListener = {.cleared = onGrabCleared};
    grab_ = hyprland_focus_grab_manager_v1_create_grab(app_.focusGrabManager());
    hyprland_focus_grab_v1_add_listener(grab_, &grabListener, this);
    hyprland_focus_grab_v1_add_surface(grab_, surface_);
    hyprland_focus_grab_v1_commit(grab_);
}

void Overview::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Overview::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                           std::uint32_t width, std::uint32_t height) {
    auto& overview = *static_cast<Overview*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    overview.width_ = width ? static_cast<int>(width) : 1920;
    overview.height_ = height ? static_cast<int>(height) : 1080;
    overview.animating_ = true;
    overview.lastFrame_ = Clock::now();
    overview.draw();
}

void Overview::onClosed(void* data, zwlr_layer_surface_v1*) {
    auto& overview = *static_cast<Overview*>(data);
    overview.open_ = false;
    overview.present_.jump(0.0f);
    overview.present_.setTarget(0.0f);
    overview.drawn_ = true;
}

void Overview::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& overview = *static_cast<Overview*>(data);
    if (!overview.fractionalScale_) overview.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Overview::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Overview*>(data)->setScale(scale120);
}

void Overview::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& overview = *static_cast<Overview*>(data);
    wl_callback_destroy(callback);
    overview.frame_ = nullptr;
    if (overview.dirty_) overview.draw();
}
