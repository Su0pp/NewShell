#include "settings_window.hpp"

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <format>

#include "app.hpp"
#include "settings.hpp"

using namespace std::chrono_literals;

namespace {
constexpr auto blink = 530ms;
constexpr int leastWidth = 620, leastHeight = 420;
}  // namespace

SettingsWindow::SettingsWindow(App& app, int page) : Window(app), app_(app), page_(page) {
    width_ = 1040;
    height_ = 760;
    static const xdg_surface_listener shellListener = {
        .configure = [](void* data, xdg_surface* surface, std::uint32_t serial) {
            auto& self = *static_cast<SettingsWindow*>(data);
            xdg_surface_ack_configure(surface, serial);
            self.configured(self.nextWidth_, self.nextHeight_);
        },
    };
    static const xdg_toplevel_listener toplevelListener = {
        .configure =
            [](void* data, xdg_toplevel*, std::int32_t width, std::int32_t height, wl_array*) {
                static_cast<SettingsWindow*>(data)->nextWidth_ = width;
                static_cast<SettingsWindow*>(data)->nextHeight_ = height;
            },
        .close = [](void* data, xdg_toplevel*) { static_cast<SettingsWindow*>(data)->close(); },
        .configure_bounds = [](void*, xdg_toplevel*, std::int32_t, std::int32_t) {},
        .wm_capabilities = [](void*, xdg_toplevel*, wl_array*) {},
    };
    shellSurface_ = xdg_wm_base_get_xdg_surface(app_.windowShell(), surface_);
    xdg_surface_add_listener(shellSurface_, &shellListener, this);
    toplevel_ = xdg_surface_get_toplevel(shellSurface_);
    xdg_toplevel_add_listener(toplevel_, &toplevelListener, this);
    xdg_toplevel_set_title(toplevel_, "NewShell Settings");
    xdg_toplevel_set_app_id(toplevel_, appId);
    xdg_toplevel_set_min_size(toplevel_, leastWidth, leastHeight);
    wl_surface_commit(surface_);
}

SettingsWindow::~SettingsWindow() {
    // A setup nobody has said yes to does not stay.
    if (Displays* displays = app_.displays()) {
        displays->goBack();
    }
    release();
    if (toplevel_) xdg_toplevel_destroy(toplevel_);
    if (shellSurface_) xdg_surface_destroy(shellSurface_);
}

void SettingsWindow::refresh() {
    stale_ = true;
    requestRedraw();
}

// ---- What is shown ---------------------------------------------------------------------------

void SettingsWindow::build() {
    syncPlan();
    const float rowWidth = settingsRowWidth(static_cast<float>(width_));
    if (!stale_ && builtFor_ == rowWidth) return;
    stale_ = false;
    builtFor_ = rowWidth;
    items_ = settingsItems(page_, search_, app_.displays(), plan_, selected_);
    measureSettings(items_, app_.renderer(), rowWidth);
}

float SettingsWindow::maxScroll() const { return std::max(0.0f, contentHeight_ - scene_.listClip.height); }

bool SettingsWindow::blocked() const {
    return app_.displays() && app_.displays()->state() == Displays::State::Trial;
}

bool SettingsWindow::overClickable() const {
    const ControlKind kind = ui_.hovered().kind;
    return isClickable(ui_.hovered()) && kind != ControlKind::SettingsSearch;
}

void SettingsWindow::show(int page) {
    page_ = std::clamp(page, 0, static_cast<int>(settingsPages().size()) - 1);
    search_.clear();
    searchChosen_ = false;
    editing_.clear();
    closeMenu();
    scroll_.setTarget(0);
    scroll_.jump(0);
    refresh();
}

bool SettingsWindow::caretShown() const {
    const auto since = std::chrono::steady_clock::now() - typedAt_;
    return since < blink || (since / blink) % 2 == 0;
}
int SettingsWindow::blinkWait() const {
    if (!keyboard_ || !textShown()) return -1;
    const auto since = std::chrono::steady_clock::now() - typedAt_;
    return static_cast<int>(std::chrono::ceil<std::chrono::milliseconds>(blink - since % blink).count());
}
void SettingsWindow::blinkTick() {
    if (keyboard_ && textShown() && caretShown() != blinkShown_) requestRedraw();
}
void SettingsWindow::keyboard(bool here) {
    keyboard_ = here;
    typedAt_ = std::chrono::steady_clock::now();
    if (!here && !editing_.empty()) commitEdit();
    requestRedraw();
}

// ---- The monitors --------------------------------------------------------------------------------

Displays::Setup* SettingsWindow::chosen() {
    const auto found = std::ranges::find(plan_, selected_, &Displays::Setup::name);
    return found == plan_.end() ? nullptr : &*found;
}

// Starts over from how things are whenever that changes.
void SettingsWindow::syncPlan() {
    const Displays* displays = app_.displays();
    if (!displays || displaysSeen_ == displays->revision()) return;
    displaysSeen_ = displays->revision();
    stale_ = true;
    if (displays->state() == Displays::State::Failed) return;  // what was refused stays to be changed
    const std::vector<Displays::Setup> now = displays->current();
    const bool same = now.size() == planBase_.size() &&
                      std::ranges::equal(now, planBase_, [](const auto& a, const auto& b) { return a.name == b.name && a.same(b); });
    if (!same) {
        plan_ = planBase_ = now;
        moving_.clear();
        if (menuKey_ == "size" || menuKey_ == "rate" || menuKey_ == "scale" || menuKey_ == "turn") closeMenu();
    }
    if (!chosen() && !plan_.empty()) {
        const auto on = std::ranges::find_if(plan_, &Displays::Setup::enabled);
        selected_ = on == plan_.end() ? plan_.front().name : on->name;
    }
}

bool SettingsWindow::planChanged() const {
    return !std::ranges::equal(plan_, planBase_, [](const auto& a, const auto& b) { return a.name == b.name && a.same(b); });
}

// One got another size: what was to the right of it, or below, follows its edge.
void SettingsWindow::resized(const Displays::Setup& before, Displays::Setup& after) {
    const int wider = after.logicalWidth() - before.logicalWidth(), taller = after.logicalHeight() - before.logicalHeight();
    for (Displays::Setup& other : plan_) {
        if (&other == &after || !other.enabled) continue;
        if (other.x >= before.x + before.logicalWidth()) other.x += wider;
        else if (other.y >= before.y + before.logicalHeight()) other.y += taller;
    }
    Displays::settle(plan_, "");
}

// ---- Changing things -----------------------------------------------------------------------------

void SettingsWindow::changed(const std::string& key) {
    app_.settingChanged(key);
    refresh();
}

void SettingsWindow::beginEdit(const std::string& key) {
    closeMenu();
    editing_ = key;
    editText_ = Settings::get().show(key);
    editFresh_ = true;
    typedAt_ = std::chrono::steady_clock::now();
}

void SettingsWindow::commitEdit() {
    const std::string key = std::exchange(editing_, "");
    if (key.empty()) return;
    char* end = nullptr;
    const double wanted = std::strtod(editText_.c_str(), &end);
    if (!editText_.empty() && end != editText_.c_str() && *end == '\0' && Settings::get().set(key, wanted)) changed(key);
    else refresh();
}

void SettingsWindow::slide() {
    const std::optional<Rect> area = scene_.areaOf({ControlKind::SettingsSlider, sliding_});
    const Settings::Def* def = Settings::get().find(sliding_);
    if (!area || !def || !pointer_) return;
    const float along = std::clamp((pointer_->x - area->x - theme::sliderHandle / 2.0f) / (area->width - theme::sliderHandle), 0.0f, 1.0f);
    const double value = def->min + std::round(std::pow(static_cast<double>(along), settingsCurve(*def)) * (def->max - def->min) / def->step) * def->step;
    if (Settings::get().set(sliding_, value)) changed(sliding_);
}

void SettingsWindow::openMenu(const std::string& key) {
    const bool open = menuKey_ == key;
    closeMenu();
    if (open) return;
    menuKey_ = key;
    menuCurrent_ = -1;
    menuScroll_ = 0;
    if (const Settings::Def* def = Settings::get().find(key)) {
        for (std::size_t i = 0; i < def->choices.size(); ++i) options_.push_back({def->choices[i], static_cast<double>(i)});
        menuCurrent_ = static_cast<int>(Settings::get().value(key));
        return;
    }
    const Displays::Setup* setup = chosen();
    const Displays* displays = app_.displays();
    if (!setup || !displays) return;
    const auto monitor = std::ranges::find(displays->monitors(), selected_, &Displays::Monitor::name);
    if (monitor == displays->monitors().end()) return;
    const auto add = [&](Option option, bool current) {
        if (current) menuCurrent_ = static_cast<int>(options_.size());
        options_.push_back(std::move(option));
    };
    if (key == "size") {
        for (const Displays::Mode& mode : monitor->modes) {
            if (std::ranges::any_of(options_, [&](const Option& o) { return o.width == mode.width && o.height == mode.height; })) continue;
            const bool native = std::ranges::any_of(monitor->modes, [&](const Displays::Mode& m) {
                return m.preferred && m.width == mode.width && m.height == mode.height;
            });
            add({std::format("{} \u00d7 {}{}", mode.width, mode.height, native ? "  \u00b7  own" : ""), 0, mode.width, mode.height},
                mode.width == setup->width && mode.height == setup->height);
        }
    } else if (key == "rate") {
        for (const Displays::Mode& mode : monitor->modes) {
            if (mode.width != setup->width || mode.height != setup->height) continue;
            const std::string words = std::format("{:.2f} Hz", mode.refresh / 1000.0);
            if (std::ranges::any_of(options_, [&](const Option& o) { return o.text == words; })) continue;
            add({words, 0, 0, 0, mode.refresh}, mode.refresh == setup->refresh);
        }
    } else if (key == "scale") {
        std::vector<double> scales = Displays::scalesFor(setup->width, setup->height);
        if (std::ranges::none_of(scales, [&](double s) { return std::abs(s - setup->scale) < 0.006; })) scales.push_back(setup->scale);
        std::ranges::sort(scales);
        for (const double scale : scales) add({std::format("{}%", std::lround(scale * 100)), scale}, std::abs(scale - setup->scale) < 0.006);
    } else if (key == "turn") {
        const char* names[] = {"None", "90\u00b0", "180\u00b0", "270\u00b0"};
        for (int i = 0; i < 4; ++i) add({names[i], static_cast<double>(i)}, i == setup->transform);
    }
    if (options_.empty()) {
        closeMenu();
        return;
    }
}

void SettingsWindow::choose(int option) {
    if (option < 0 || option >= static_cast<int>(options_.size())) return;
    const Option picked = options_[static_cast<std::size_t>(option)];
    const std::string key = menuKey_;
    closeMenu();
    if (Settings::get().find(key)) {
        if (Settings::get().set(key, picked.value)) changed(key);
        return;
    }
    Displays::Setup* setup = chosen();
    Displays* displays = app_.displays();
    if (!setup || !displays) return;
    displays->acknowledge();
    const Displays::Setup before = *setup;
    if (key == "size") {
        setup->width = picked.width;
        setup->height = picked.height;
        // The refresh rate stays if this resolution has it; otherwise the highest.
        const auto monitor = std::ranges::find(displays->monitors(), selected_, &Displays::Monitor::name);
        int highest = 0;
        bool stays = false;
        if (monitor != displays->monitors().end()) {
            for (const Displays::Mode& mode : monitor->modes) {
                if (mode.width != picked.width || mode.height != picked.height) continue;
                highest = std::max(highest, mode.refresh);
                stays |= std::abs(mode.refresh - before.refresh) <= 50;
            }
        }
        if (!stays) setup->refresh = highest;
        // And the scale goes to the nearest that divides the new size evenly.
        const std::vector<double> scales = Displays::scalesFor(setup->width, setup->height);
        setup->scale = *std::ranges::min_element(scales, {}, [&](double s) { return std::abs(s - before.scale); });
    } else if (key == "rate") {
        setup->refresh = picked.refresh;
    } else if (key == "scale") {
        setup->scale = picked.value;
    } else if (key == "turn") {
        setup->transform = static_cast<int>(picked.value);
    }
    resized(before, *setup);
}

void SettingsWindow::act(const Control& clicked) {
    Settings& settings = Settings::get();
    Displays* displays = app_.displays();
    if (blocked()) {
        // Only the question can be answered.
        if (clicked == Control{ControlKind::SettingsAction, "keep"}) displays->keep();
        else if (clicked == Control{ControlKind::SettingsAction, "back"}) displays->goBack();
        refresh();
        return;
    }
    if (!editing_.empty() && clicked != Control{ControlKind::SettingsValue, editing_}) commitEdit();
    if (clicked.kind != ControlKind::SettingsMenuItem && clicked.kind != ControlKind::SettingsChoice) closeMenu();
    const std::string& key = clicked.id;
    switch (clicked.kind) {
        case ControlKind::SettingsPage: show(std::atoi(key.c_str())); break;
        case ControlKind::SettingsClear: search_.clear(); scroll_.setTarget(0); break;
        case ControlKind::SettingsClose: close(); return;
        case ControlKind::SettingsRow:
            if (key == "on") {
                if (Displays::Setup* setup = chosen(); setup && displays) {
                    displays->acknowledge();
                    setup->enabled = !setup->enabled;
                    Displays::settle(plan_, setup->enabled ? setup->name : "");
                }
            } else if (settings.set(key, settings.value(key) != 0 ? 0 : 1)) {
                changed(key);
            }
            break;
        case ControlKind::SettingsMinus:
            if (settings.nudge(key, -1)) changed(key);
            break;
        case ControlKind::SettingsPlus:
            if (settings.nudge(key, 1)) changed(key);
            break;
        case ControlKind::SettingsReset:
            if (settings.reset(key)) changed(key);
            break;
        case ControlKind::SettingsValue:
            if (editing_ != key) beginEdit(key);
            break;
        case ControlKind::SettingsChoice: openMenu(key); break;
        case ControlKind::SettingsMenuItem: choose(std::atoi(key.c_str())); break;
        case ControlKind::DisplayTile: selected_ = key; break;
        case ControlKind::SettingsAction:
            if (key == "displays") show(settingsDisplayPage);
            else if (key == "wallpaper") app_.defer([&app = app_] { app.openSwitcher(""); });
            else if (key == "shortcuts") app_.defer([&app = app_] { app.openLauncher("", ":shortcuts"); });
            else if (key == "event") app_.defer([&app = app_] { app.openLauncher("", ":event"); });
            else if (key == "calendars") app_.defer([&app = app_] { app.openLauncher("", ":calendars"); });
            else if (key == "location") app_.defer([&app = app_] { app.openLauncher("", ":location"); });
            else if (displays && key == "forget") app_.forgetDisplays();
            else if (displays && key == "discard") {
                displays->acknowledge();
                plan_ = planBase_;
            } else if (displays && key == "apply") {
                displays->acknowledge();
                displays->attempt(plan_);
            }
            break;
        default: break;
    }
    refresh();
}

// ---- Input ----------------------------------------------------------------------------------------

bool SettingsWindow::pointerMoved(float x, float y) {
    pointer_ = {x, y};
    if (!sliding_.empty()) {
        slide();
        return false;
    }
    if (!moving_.empty()) {
        moveX_ = x - moveFrom_.x;
        moveY_ = y - moveFrom_.y;
        requestRedraw();
        return false;
    }
    return Window::pointerMoved(x, y);
}

void SettingsWindow::pointerLeft() {
    if (held_) pointer_.reset();
    else Window::pointerLeft();
}

void SettingsWindow::pointerButton(bool pressed) {
    held_ = pressed;
    if (pressed) {
        ui_.press();
        const Control over = ui_.hovered();
        if (blocked()) {
            requestRedraw();
            return;
        }
        // Beside an open menu: that closes it and does nothing else.
        if (!menuKey_.empty() && over == Control{ControlKind::Panel, "menu"}) {
            closeMenu();
            swallow_ = true;
            refresh();
            return;
        }
        if (!editing_.empty() && over != Control{ControlKind::SettingsValue, editing_}) commitEdit();
        // The search field is chosen by a click, and left by one anywhere else.
        const bool choose = over.kind == ControlKind::SettingsSearch || over.kind == ControlKind::SettingsClear;
        if (choose != searchChosen_) {
            searchChosen_ = choose;
            typedAt_ = std::chrono::steady_clock::now();
        }
        if (over.kind == ControlKind::SettingsSlider) {
            if (!editing_.empty()) commitEdit();
            closeMenu();
            sliding_ = over.id;
            slide();
        } else if (over.kind == ControlKind::DisplayTile && pointer_ && menuKey_.empty()) {
            selected_ = over.id;
            stale_ = true;
            const Displays* displays = app_.displays();
            const Displays::Setup* setup = chosen();
            if (setup && setup->enabled && displays && displays->state() != Displays::State::Applying &&
                std::ranges::count_if(plan_, &Displays::Setup::enabled) > 1) {
                moving_ = over.id;
                moveFrom_ = *pointer_;
                moveX_ = moveY_ = 0;
            }
        }
        requestRedraw();
        return;
    }
    if (!sliding_.empty()) {
        sliding_.clear();
        ui_.release();
        refresh();
        return;
    }
    if (!moving_.empty()) {
        Displays::Setup* setup = chosen();
        const std::string moved = std::exchange(moving_, "");
        ui_.release();
        // A few pixels are a click with a shaky hand.
        if (setup && std::hypot(moveX_, moveY_) > 4 && arrangeScale_ > 0) {
            if (Displays* displays = app_.displays()) displays->acknowledge();
            setup->x += static_cast<int>(std::lround(moveX_ / arrangeScale_));
            setup->y += static_cast<int>(std::lround(moveY_ / arrangeScale_));
            // Nearly in line with another's edge is meant to be in line.
            const int reach = static_cast<int>(12 / arrangeScale_);
            for (const Displays::Setup& other : plan_) {
                if (&other == setup || !other.enabled) continue;
                const auto snap = [&](int& at, int size, int start, int length) {
                    for (const int edge : {start, start + length - size, start + (length - size) / 2})
                        if (std::abs(at - edge) <= reach) {
                            at = edge;
                            return;
                        }
                };
                snap(setup->x, setup->logicalWidth(), other.x, other.logicalWidth());
                snap(setup->y, setup->logicalHeight(), other.y, other.logicalHeight());
            }
            Displays::settle(plan_, moved);
        }
        moveX_ = moveY_ = 0;
        refresh();
        return;
    }
    const Control clicked = ui_.release();
    if (std::exchange(swallow_, false)) {
        requestRedraw();
        return;
    }
    if (clicked.kind != ControlKind::None) act(clicked);
    else requestRedraw();
}

void SettingsWindow::pointerScrolled(int steps) {
    if (blocked()) return;
    if (!menuKey_.empty() && menuHidden_ > 0) {
        menuScroll_ = std::clamp(menuScroll_ + static_cast<float>(steps) * 38, 0.0f, menuHidden_);
        requestRedraw();
        return;
    }
    closeMenu();
    scroll_.setTarget(std::clamp(scroll_.target() + static_cast<float>(steps) * 72, 0.0f, maxScroll()));
    requestRedraw();
}

void SettingsWindow::dismiss() {
    if (blocked()) app_.displays()->goBack();
    else if (!menuKey_.empty()) closeMenu();
    else if (!editing_.empty()) editing_.clear();
    else if (!search_.empty()) search_.clear();
    else searchChosen_ = false;
    refresh();
}

void SettingsWindow::typed(const KeyPress& press) {
    if (blocked()) return;  // it is answered with the pointer, or Escape
    typedAt_ = std::chrono::steady_clock::now();
    const auto shorten = [](std::string& text) {
        while (!text.empty()) {
            const auto last = static_cast<unsigned char>(text.back());
            text.pop_back();
            if ((last & 0xC0) != 0x80) break;
        }
    };
    if (!editing_.empty()) {
        const auto accept = [&](const std::string& text) {
            if (std::exchange(editFresh_, false)) editText_.clear();
            for (const char ch : text) {
                if (editText_.size() >= 12) break;
                if ((ch >= '0' && ch <= '9') || ch == '.' || ch == '-') editText_ += ch;
                else if (ch == ',') editText_ += '.';
            }
        };
        switch (press.kind) {
            case KeyPress::Kind::Text: accept(press.text); break;
            case KeyPress::Kind::Paste:
                if (app_.input()) accept(app_.input()->clipboardText());
                break;
            case KeyPress::Kind::Backspace:
                if (editFresh_ || press.ctrl) editText_.clear();
                else shorten(editText_);
                editFresh_ = false;
                break;
            case KeyPress::Kind::Enter:
            case KeyPress::Kind::Tab: commitEdit(); return;
            default: break;
        }
        requestRedraw();
        return;
    }
    const std::string before = search_;
    switch (press.kind) {
        case KeyPress::Kind::Text:
            if (search_.empty() && press.text == " ") break;
            if (search_.size() < 60) search_ += press.text;
            break;
        case KeyPress::Kind::Paste:
            if (app_.input()) {
                std::string pasted = app_.input()->clipboardText();
                pasted.resize(std::min(pasted.find_first_of("\r\n"), pasted.size()));
                if (search_.size() + pasted.size() < 60) search_ += pasted;
            }
            break;
        case KeyPress::Kind::Backspace:
            if (press.ctrl) search_.clear();
            else shorten(search_);
            break;
        case KeyPress::Kind::Tab: {
            const int count = static_cast<int>(settingsPages().size());
            show((page_ + (press.shift ? count - 1 : 1)) % count);
            return;
        }
        case KeyPress::Kind::Down: pointerScrolled(1); return;
        case KeyPress::Kind::Up: pointerScrolled(-1); return;
        case KeyPress::Kind::PageDown: pointerScrolled(6); return;
        case KeyPress::Kind::PageUp: pointerScrolled(-6); return;
        case KeyPress::Kind::Home: scroll_.setTarget(0); requestRedraw(); return;
        case KeyPress::Kind::End: scroll_.setTarget(maxScroll()); requestRedraw(); return;
        default: return;
    }
    if (search_ == before) return;
    closeMenu();
    scroll_.setTarget(0);
    scroll_.jump(0);
    refresh();
}

// ---- Drawing -----------------------------------------------------------------------------------------

Scene SettingsWindow::layout(Renderer& renderer) {
    build();
    SettingsState state;
    state.page = page_;
    state.items = items_;
    state.search = search_;
    state.searching = !search_.empty();
    state.searchChosen = searchChosen_ && keyboard_;
    if (state.searching) state.searchWidth = renderer.textWidth(search_, settingsSearchStyle());
    state.caret = blinkShown_ = keyboard_ && caretShown();
    state.scroll = scroll_.value();
    state.editing = editing_;
    state.editText = editText_;
    if (!editing_.empty() && !editText_.empty()) state.editWidth = renderer.textWidth(editText_, settingsValueStyle(theme::primary));
    state.menuKey = menuKey_;
    for (const Option& option : options_) state.menu.push_back(option.text);
    state.menuCurrent = menuCurrent_;
    state.menuScroll = menuScroll_;
    state.plan = plan_;
    state.selected = selected_;
    state.moving = moving_;
    state.moveX = moveX_;
    state.moveY = moveY_;
    state.version = NEWSHELL_VERSION;
    if (const Displays* displays = app_.displays()) {
        state.planChanged = planChanged();
        state.applying = displays->state() == Displays::State::Applying;
        state.failed = displays->state() == Displays::State::Failed;
        if (displays->state() == Displays::State::Trial) state.trialLeft = displays->secondsLeft();
    }
    SettingsScene scene = layoutSettings(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    contentHeight_ = scene.contentHeight;
    arrangeScale_ = scene.arrangeScale;
    menuHidden_ = scene.menuHidden;
    return scene;
}

void SettingsWindow::laidOut() {
    // The page may have become shorter.
    if (scroll_.target() > maxScroll()) scroll_.setTarget(maxScroll());
    // Opaque all over: what lies behind need not be drawn.
    wl_region* region = wl_compositor_create_region(app_.compositor());
    wl_region_add(region, 0, 0, width_, height_);
    wl_surface_set_opaque_region(surface_, region);
    wl_region_destroy(region);
}

// What is being dragged stays the one in hand.
std::optional<Control> SettingsWindow::under() const { return held_ ? std::nullopt : Window::under(); }
