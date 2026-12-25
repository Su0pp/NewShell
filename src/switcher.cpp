#include "switcher.hpp"

#include <wayland-egl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>
#include <stdexcept>

#include "app.hpp"
#include "desktop.hpp"

namespace {

using namespace std::chrono_literals;

// The switcher sits above a bottom bar, and just above the screen's edge otherwise.
constexpr int barClearance = theme::barHeight + 2 * theme::barMargin - 4;

std::string lowered(std::string text) {
    std::ranges::transform(text, text.begin(), [](unsigned char c) { return std::tolower(c); });
    return text;
}

std::string sizeText(std::uintmax_t bytes) {
    char buffer[32];
    if (bytes >= 1024 * 1024) {
        std::snprintf(buffer, sizeof buffer, "%.1f MB", static_cast<double>(bytes) / (1024 * 1024));
    } else {
        std::snprintf(buffer, sizeof buffer, "%.0f KB", static_cast<double>(bytes) / 1024);
    }
    return buffer;
}

}  // namespace

Switcher::Switcher(App& app, wl_output* output, std::string outputName,
                   std::vector<std::string> monitors)
    : app_(app), outputName_(std::move(outputName)), monitors_(std::move(monitors)) {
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

    Wallpapers& wallpapers = app_.wallpapers();
    wallpapers.reload();
    target_ = outputName_;
    for (const std::string& monitor : monitors_) active_[monitor] = wallpapers.current(monitor);
    refilter();
    // Start on the picture this monitor shows.
    const std::string& now = active_[outputName_];
    for (std::size_t i = 0; i < shown_.size(); ++i) {
        if (wallpapers.files()[shown_[i]].path == now) index_ = static_cast<int>(i);
    }
    position_.jump(static_cast<float>(index_));
    position_.setTarget(static_cast<float>(index_));
    seed_ = static_cast<std::uint32_t>(std::chrono::steady_clock::now().time_since_epoch().count());

    surface_ = wl_compositor_create_surface(app_.compositor());
    wl_surface_add_listener(surface_, &surfaceListener, this);
    if (app_.viewporter()) {
        viewport_ = wp_viewporter_get_viewport(app_.viewporter(), surface_);
        if (app_.fractionalScaleManager()) {
            fractionalScale_ = wp_fractional_scale_manager_v1_get_fractional_scale(
                app_.fractionalScaleManager(), surface_);
            wp_fractional_scale_v1_add_listener(fractionalScale_, &fractionalListener, this);
        }
    }

    layerSurface_ = zwlr_layer_shell_v1_get_layer_surface(
        app_.layerShell(), surface_, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-wallpapers");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM);
    // Tall enough for the panel; it is as wide as the monitor (the panel is centred in it).
    // The height is worked out for a typical width and fixed up when the width is known.
    zwlr_layer_surface_v1_set_size(layerSurface_, 0, 460);
    zwlr_layer_surface_v1_set_margin(layerSurface_, 0, 0, app_.atBottom() ? barClearance : 0, 0);
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    slide_.setTarget(1.0f);
    wl_surface_commit(surface_);
}

Switcher::~Switcher() {
    if (grab_) hyprland_focus_grab_v1_destroy(grab_);
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Switcher::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Switcher::close() {
    if (!open_) return;
    open_ = false;
    slide_.setTarget(0.0f);
    if (grab_) {
        hyprland_focus_grab_v1_destroy(grab_);
        grab_ = nullptr;
    }
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    requestRedraw();
}

void Switcher::dismiss() {
    if (!open_) return;
    if (!query_.empty()) {
        query_.clear();
        allSelected_ = false;
        refilter();
        select(0);
        requestRedraw();
        return;
    }
    close();
}

std::string Switcher::targetMonitor() const { return target_ == "all" ? std::string{} : target_; }

// The pictures whose names hold what was typed.
void Switcher::refilter() {
    const auto& files = app_.wallpapers().files();
    const std::string needle = lowered(query_);
    shown_.clear();
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (needle.empty() || lowered(files[i].name).find(needle) != std::string::npos)
            shown_.push_back(i);
    }
}

void Switcher::select(int index) {
    if (shown_.empty()) {
        index_ = 0;
    } else {
        index_ = std::clamp(index, 0, static_cast<int>(shown_.size()) - 1);
    }
    position_.setTarget(static_cast<float>(index_));
}

void Switcher::apply() {
    if (shown_.empty()) return;
    const Wallpaper& wallpaper = app_.wallpapers().files()[shown_[static_cast<std::size_t>(index_)]];
    const std::string monitor = targetMonitor();
    app_.wallpapers().setMonitors(app_.outputNames());
    app_.wallpapers().apply(wallpaper.path, monitor);
    if (monitor.empty()) {
        for (const std::string& name : monitors_) active_[name] = wallpaper.path;
    } else {
        active_[monitor] = wallpaper.path;
    }
}

void Switcher::shuffle() {
    if (shown_.empty()) return;
    std::minstd_rand random(seed_++);
    int pick = index_;
    if (shown_.size() > 1) {
        pick = static_cast<int>(random() % (shown_.size() - 1));
        if (pick >= index_) ++pick;  // never the one already selected
    }
    select(pick);
    apply();
}

void Switcher::typed(const KeyPress& press) {
    if (!open_) return;
    const auto previous = [&](std::size_t at) {
        while (at > 0 && (static_cast<unsigned char>(query_[--at]) & 0xc0) == 0x80) {}
        return at;
    };
    bool changedQuery = false;
    // A selection of everything is replaced by what is typed or pasted, and removed by a delete key.
    const auto dropSelection = [&] {
        if (allSelected_) {
            query_.clear();
            allSelected_ = false;
            changedQuery = true;
        }
    };
    switch (press.kind) {
        case KeyPress::Kind::Text:
            dropSelection();
            if (query_.size() < 64) {
                query_ += press.text;
                changedQuery = true;
            }
            break;
        case KeyPress::Kind::Backspace:
            if (allSelected_) {
                dropSelection();
            } else if (!query_.empty()) {
                if (press.ctrl) {
                    query_.clear();
                } else {
                    query_.erase(previous(query_.size()));
                }
                changedQuery = true;
            }
            break;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                dropSelection();
                std::string pasted = input->clipboardText();
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos)
                    pasted.resize(end);
                if (query_.size() + pasted.size() <= 64) {
                    query_ += pasted;
                    changedQuery = true;
                }
            }
            break;
        case KeyPress::Kind::SelectAll: allSelected_ = !query_.empty(); break;
        case KeyPress::Kind::Copy:
        case KeyPress::Kind::Cut:
            if (allSelected_) {
                launchCommand({"wl-copy", "--", query_});
                if (press.kind == KeyPress::Kind::Cut) dropSelection();
            }
            break;
        case KeyPress::Kind::Left: allSelected_ = false; select(index_ - 1); break;
        case KeyPress::Kind::Right: allSelected_ = false; select(index_ + 1); break;
        case KeyPress::Kind::Home: allSelected_ = false; select(0); break;
        case KeyPress::Kind::End: allSelected_ = false; select(static_cast<int>(shown_.size()) - 1); break;
        case KeyPress::Kind::Enter: apply(); break;
        case KeyPress::Kind::Delete:
            dropSelection();
            break;
        case KeyPress::Kind::Up:
        case KeyPress::Kind::Down:
        case KeyPress::Kind::Tab:
        case KeyPress::Kind::PageUp:
        case KeyPress::Kind::PageDown:
        case KeyPress::Kind::Menu:
        case KeyPress::Kind::Rename:
        case KeyPress::Kind::Shortcut:
        case KeyPress::Kind::Other: break;
    }
    if (changedQuery) {
        refilter();
        select(0);
        position_.jump(0);
    }
    requestRedraw();
}

// ---- Pointer ------------------------------------------------------------------

bool Switcher::outsidePanel() const {
    if (!pointer_) return false;
    return std::ranges::none_of(scene_.popupPanels, [&](const Rect& panel) {
        return pointer_->x >= panel.x && pointer_->x < panel.x + panel.width &&
               pointer_->y >= panel.y && pointer_->y < panel.y + panel.height;
    });
}

bool Switcher::pointerMoved(float x, float y) {
    pointer_ = Point{x, y};
    const Control control = scene_.controlAt(x, y);
    if (control == ui_.hovered()) return false;
    ui_.hover(control);
    requestRedraw();
    return true;
}

void Switcher::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    requestRedraw();
}

void Switcher::pointerButton(bool pressed) {
    if (!open_) return;
    if (pressed) {
        if (outsidePanel()) {
            close();
            return;
        }
        ui_.press();
    } else {
        activate(ui_.release());
    }
    requestRedraw();
}

void Switcher::activate(const Control& clicked) {
    switch (clicked.kind) {
        case ControlKind::WallCard: {
            const int index = std::atoi(clicked.id.c_str());
            if (index == index_) {
                apply();
            } else {
                select(index);
            }
            break;
        }
        case ControlKind::WallTarget: target_ = clicked.id; break;
        case ControlKind::WallShuffle: shuffle(); break;
        default: break;
    }
}

void Switcher::pointerScrolled(int steps) {
    if (!open_) return;
    select(index_ + steps);
    requestRedraw();
}

// ---- Drawing ------------------------------------------------------------------

void Switcher::advanceAnimations() {
    const auto now = std::chrono::steady_clock::now();
    if (animating_) {
        const float elapsed = std::chrono::duration<float>(now - lastFrame_).count();
        const float seconds = std::min(elapsed, 0.05f) * theme::motionSpeed;
        ui_.advance(seconds);
        slide_.step(seconds);
        position_.step(seconds);
    }
    lastFrame_ = now;
}

SwitcherState Switcher::gather() {
    Wallpapers& wallpapers = app_.wallpapers();
    const auto& files = wallpapers.files();
    SwitcherState state;
    state.slide = slide_.value();
    state.position = position_.value();
    state.count = static_cast<int>(shown_.size());
    state.total = static_cast<int>(files.size());
    state.selected = index_;
    state.query = query_;
    state.selectToX = allSelected_ && !query_.empty() ? app_.renderer().textWidth(query_, switcherQueryStyle()) : 0.0f;
    state.folder = wallpapers.folder();
    if (const char* home = std::getenv("HOME"); home && state.folder.rfind(home, 0) == 0)
        state.folder = "~" + state.folder.substr(std::string(home).size());

    // The picture whose wallpaper tick shows: what the target monitor has now.
    const std::string& watched = active_[target_ == "all" ? outputName_ : target_];
    const int around = 4;
    const int first = std::max(0, static_cast<int>(std::floor(position_.value())) - around);
    const int last = std::min(state.count - 1, static_cast<int>(std::ceil(position_.value())) + around);
    // Ask for the middle ones first: the latest request is served first.
    for (int i = last; i >= first; --i) {
        const std::size_t file = shown_[static_cast<std::size_t>(i)];
        SwitcherCard card;
        card.index = i;
        card.thumbnail = wallpapers.thumbnail(file);
        card.active = files[file].path == watched;
        state.cards.push_back(std::move(card));
    }
    const int middle = std::clamp(static_cast<int>(std::lround(position_.value())), 0, std::max(0, state.count - 1));
    if (state.count > 0) {
        // Make the middle one the most recent request.
        wallpapers.thumbnail(shown_[static_cast<std::size_t>(middle)]);
        const Wallpaper& selected = files[shown_[static_cast<std::size_t>(middle)]];
        state.name = selected.name;
        std::string detail;
        if (selected.width > 0)
            detail = std::to_string(selected.width) + " × " + std::to_string(selected.height) + "  •  ";
        switch (Animated::kindByName(selected.path)) {
        case Animated::Kind::Video: detail += "video  •  "; break;
        case Animated::Kind::Gif: detail += "GIF  •  "; break;
        default: break;
        }
        detail += sizeText(selected.bytes) + "  •  " + std::to_string(middle + 1) + " of " +
                  std::to_string(state.count);
        state.detail = detail;
    }
    if (monitors_.size() >= 2) {
        state.chips.push_back({"all", "All monitors", target_ == "all"});
        for (const std::string& monitor : monitors_) state.chips.push_back({monitor, monitor, target_ == monitor});
    }
    return state;
}

void Switcher::draw() {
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
    const SwitcherState state = gather();
    scene_ = layoutSwitcher(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    setInputRegion();
    syncGrab();
    if (pointer_) {
        const Control under = scene_.controlAt(pointer_->x, pointer_->y);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    animating_ = ui_.moving() || !slide_.resting() || !position_.resting();

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    for (const Shape& shape : scene_.top.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Label& label : scene_.top.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void Switcher::setInputRegion() {
    wl_region* region = wl_compositor_create_region(app_.compositor());
    // Only the panel takes clicks, and not once it is on its way out.
    if (open_) {
        for (const Rect& panel : scene_.popupPanels)
            wl_region_add(region, static_cast<int>(panel.x), static_cast<int>(panel.y),
                          static_cast<int>(panel.width) + 1, static_cast<int>(panel.height) + 1);
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

void Switcher::onGrabCleared(void* data, hyprland_focus_grab_v1* grab) {
    auto& switcher = *static_cast<Switcher*>(data);
    hyprland_focus_grab_v1_destroy(grab);
    switcher.grab_ = nullptr;
    const bool onPanel = switcher.pointer_ && !switcher.outsidePanel();
    const bool fresh = std::chrono::steady_clock::now() - switcher.grabStart_ < 400ms;
    if (onPanel || fresh || !switcher.open_) return;
    switcher.close();
}

void Switcher::syncGrab() {
    static const bool noGrab = std::getenv("NEWSHELL_NO_FOCUS_GRAB") != nullptr;
    if (!open_ || grab_ || grabTried_ || noGrab || !app_.focusGrabManager()) return;
    grabTried_ = true;
    grabStart_ = std::chrono::steady_clock::now();
    static const hyprland_focus_grab_v1_listener grabListener = {.cleared = onGrabCleared};
    grab_ = hyprland_focus_grab_manager_v1_create_grab(app_.focusGrabManager());
    hyprland_focus_grab_v1_add_listener(grab_, &grabListener, this);
    hyprland_focus_grab_v1_add_surface(grab_, surface_);
    hyprland_focus_grab_v1_commit(grab_);
}

void Switcher::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Switcher::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                           std::uint32_t width, std::uint32_t height) {
    auto& switcher = *static_cast<Switcher*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    switcher.width_ = width ? static_cast<int>(width) : 1280;
    // Room for the panel and its margins, and for the slide.
    const float panel = switcherPanelHeight(static_cast<float>(switcher.width_));
    const int wanted = static_cast<int>(panel + 2 * switcherMargin);
    if (height != static_cast<std::uint32_t>(wanted)) {
        zwlr_layer_surface_v1_set_size(layerSurface, 0, static_cast<std::uint32_t>(wanted));
        wl_surface_commit(switcher.surface_);
    }
    switcher.height_ = wanted;
    switcher.animating_ = true;
    switcher.lastFrame_ = std::chrono::steady_clock::now();
    switcher.draw();
}

void Switcher::onClosed(void* data, zwlr_layer_surface_v1*) {
    auto& switcher = *static_cast<Switcher*>(data);
    switcher.open_ = false;
    switcher.slide_.jump(0.0f);
    switcher.slide_.setTarget(0.0f);
    switcher.drawn_ = true;
}

void Switcher::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& switcher = *static_cast<Switcher*>(data);
    if (!switcher.fractionalScale_) switcher.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Switcher::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Switcher*>(data)->setScale(scale120);
}

void Switcher::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& switcher = *static_cast<Switcher*>(data);
    wl_callback_destroy(callback);
    switcher.frame_ = nullptr;
    if (switcher.dirty_) switcher.draw();
}
