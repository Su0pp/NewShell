#include "panel.hpp"

#include <sys/statvfs.h>

#include <wayland-egl.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <stdexcept>

#include "app.hpp"
#include "config.hpp"
#include "settings.hpp"

namespace {

using namespace std::chrono_literals;

// The panel starts below the bar and its margin, so it never covers the pills.
constexpr int edgeOffset = theme::barHeight + 2 * theme::barMargin - 4;

}  // namespace

Panel::Panel(App& app, wl_output* output, std::string outputName)
    : app_(app), outputName_(std::move(outputName)) {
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
        app_.layerShell(), surface_, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-panel");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);
    const bool bottom = app_.atBottom();
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_size(layerSurface_, static_cast<std::uint32_t>(hubSurfaceWidth), 0);
    zwlr_layer_surface_v1_set_margin(layerSurface_, bottom ? 0 : edgeOffset, 0,
                                     bottom ? edgeOffset : 0, 0);
    // Not pushed aside by the bar's reserved space: the margin already clears it.
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, -1);
    // Exclusive: the click that opened the panel came before it could ask for
    // focus, and Escape has to work at once.
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);

    user_ = sys::userName();
    uptime_ = sys::uptimeText();
    uptimeRead_ = std::chrono::steady_clock::now();
    app_.lookAtBrightness();
    slide_.setTarget(1.0f);
    wl_surface_commit(surface_);
}

Panel::~Panel() {
    // Scanning is only for as long as the page is in view.
    if (Bluetooth* bluetooth = app_.bluetooth()) bluetooth->setScanning(false);
    if (Wifi* wifi = app_.wifi()) wifi->setWatching(false);
    closePrompt();
    if (grab_) hyprland_focus_grab_v1_destroy(grab_);
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Panel::requestRedraw() {
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Panel::close() {
    if (!open_) return;
    open_ = false;
    slide_.setTarget(0.0f);
    closedAt_ = std::chrono::steady_clock::now();
    closePower();
    closePrompt();
    if (Bluetooth* bluetooth = app_.bluetooth()) {
        bluetooth->setScanning(false);
        // Nobody is left to answer a pairing question.
        if (bluetooth->state().prompt.kind != BluetoothState::Prompt::Kind::None) bluetooth->answer(false);
    }
    if (Wifi* wifi = app_.wifi()) wifi->setWatching(false);
    if (grab_) {
        hyprland_focus_grab_v1_destroy(grab_);
        grab_ = nullptr;
    }
    // Nothing is typed into a panel on its way out.
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    app_.panelChanged();
    requestRedraw();
}

void Panel::reopen() {
    if (open_) return;
    open_ = true;
    slide_.setTarget(1.0f);
    closedByClick_ = false;
    grabTried_ = false;
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    syncWifi();
    app_.panelChanged();
    requestRedraw();
}

void Panel::dismiss() {
    if (!open_) return;
    if (powerOpen_) {
        closePower();
        requestRedraw();
        return;
    }
    if (prompt_.open) {
        closePrompt();
        requestRedraw();
        return;
    }
    if (Bluetooth* bluetooth = app_.bluetooth();
        bluetooth && onBluetoothPage_ && bluetooth->state().prompt.kind != BluetoothState::Prompt::Kind::None) {
        answerBluetooth(false);
        return;
    }
    close();
}

void Panel::answerBluetooth(bool accept) {
    Bluetooth* bluetooth = app_.bluetooth();
    if (!bluetooth) return;
    bluetooth->answer(accept, btTyped_);
    std::fill(btTyped_.begin(), btTyped_.end(), '\0');
    btTyped_.clear();
    requestRedraw();
}

bool Panel::closedByClickRecently() const {
    return closedByClick_ && std::chrono::steady_clock::now() - closedAt_ < 400ms;
}

bool Panel::showsProgress() const {
    return open_ && !onBluetoothPage_ && !onWifiPage_ && !onPhonePage_ && scene_.hits.size() > 0 && app_.media() &&
           app_.media()->playing();
}

void Panel::closePower() {
    powerOpen_ = false;
    power_.setTarget(0.0f);
}

void Panel::showPage(Page page) {
    onBluetoothPage_ = page == Page::Bluetooth;
    onWifiPage_ = page == Page::Wifi;
    onPhonePage_ = page == Page::Phone;
    phoneAsked_.clear();
    if (page != Page::Main) {
        subpageIsWifi_ = onWifiPage_;
        subpageIsPhone_ = onPhonePage_;
    }
    page_.setTarget(page == Page::Main ? 0.0f : 1.0f);
    bluetoothScroll_ = 0;
    wifiScroll_ = 0;
    closePower();
    closePrompt();
    // Looking for devices is for the page that lists them.
    if (!onBluetoothPage_ && app_.bluetooth()) app_.bluetooth()->setScanning(false);
    syncWifi();
}

// Networks are scanned for only while their page is in view.
void Panel::syncWifi() {
    if (Wifi* wifi = app_.wifi()) wifi->setWatching(open_ && onWifiPage_);
}

// Forgets the password too, so it does not linger in memory.
void Panel::closePrompt() {
    std::fill(prompt_.text.begin(), prompt_.text.end(), '\0');
    prompt_ = {};
}

// The field as it is drawn: dots (or the text), cut to what fits, with the caret.
WifiPrompt Panel::promptView() {
    WifiPrompt view;
    view.open = prompt_.open;
    view.ssid = prompt_.ssid;
    view.revealed = prompt_.revealed;
    view.empty = prompt_.text.empty();
    if (!prompt_.open || prompt_.text.empty()) return view;

    // The characters, each as it is shown.
    std::vector<std::string> glyphs;
    std::size_t caretGlyph = 0;
    for (std::size_t i = 0; i < prompt_.text.size();) {
        std::size_t length = 1;
        while (i + length < prompt_.text.size() &&
               (static_cast<unsigned char>(prompt_.text[i + length]) & 0xc0) == 0x80)
            ++length;
        if (i == prompt_.caret) caretGlyph = glyphs.size();
        glyphs.push_back(prompt_.revealed ? prompt_.text.substr(i, length) : "\u2022");
        i += length;
    }
    if (prompt_.caret >= prompt_.text.size()) caretGlyph = glyphs.size();
    view.ready = glyphs.size() >= 8;

    const TextStyle style = wifiFieldStyle();
    const auto joined = [&](std::size_t from, std::size_t to) {
        std::string out;
        for (std::size_t i = from; i < to; ++i) out += glyphs[i];
        return out;
    };
    const auto width = [&](std::size_t from, std::size_t to) {
        return from >= to ? 0.0f : app_.renderer().textWidth(joined(from, to), style);
    };
    std::size_t from = 0, to = glyphs.size();
    while (from < caretGlyph && width(from, caretGlyph) > wifiFieldTextWidth - 6) ++from;
    while (to > caretGlyph && width(from, to) > wifiFieldTextWidth) --to;
    view.shown = joined(from, to);
    view.caretX = width(from, caretGlyph);
    return view;
}

void Panel::typed(const KeyPress& press) {
    if (open_ && !prompt_.open && onBluetoothPage_) {
        // A pairing code: digits for a passkey, up to 16 characters for a PIN.
        Bluetooth* bluetooth = app_.bluetooth();
        if (!bluetooth) return;
        const BluetoothState::Prompt prompt = bluetooth->state().prompt;
        using Kind = BluetoothState::Prompt::Kind;
        if (prompt.kind == Kind::None) return;
        if (press.kind == KeyPress::Kind::Enter) {
            if (prompt.kind != Kind::Show) answerBluetooth(true);
            return;
        }
        if (prompt.kind != Kind::Enter) return;
        const std::size_t longest = prompt.digits ? 6 : 16;
        if (press.kind == KeyPress::Kind::Text) {
            for (const char c : press.text) {
                if (btTyped_.size() >= longest) break;
                if (prompt.digits ? (c >= '0' && c <= '9') : (c > ' ' && c < 127)) btTyped_ += c;
            }
        } else if (press.kind == KeyPress::Kind::Backspace && !btTyped_.empty()) {
            btTyped_.pop_back();
        }
        requestRedraw();
        return;
    }
    if (!open_ || !prompt_.open) return;
    std::string& text = prompt_.text;
    std::size_t& caret = prompt_.caret;
    const auto previous = [&](std::size_t at) {
        while (at > 0 && (static_cast<unsigned char>(text[--at]) & 0xc0) == 0x80) {}
        return at;
    };
    const auto next = [&](std::size_t at) {
        while (++at < text.size() && (static_cast<unsigned char>(text[at]) & 0xc0) == 0x80) {}
        return std::min(at, text.size());
    };
    const auto characters = [&] {
        std::size_t count = 0;
        for (const char c : text) count += (static_cast<unsigned char>(c) & 0xc0) != 0x80;
        return count;
    };
    constexpr std::size_t longest = 64;  // the longest key WPA takes
    const auto insert = [&](std::string added) {
        for (std::size_t i = 0; i < added.size();) {
            std::size_t length = 1;
            while (i + length < added.size() && (static_cast<unsigned char>(added[i + length]) & 0xc0) == 0x80)
                ++length;
            if (characters() >= longest) break;
            text.insert(caret, added, i, length);
            caret += length;
            i += length;
        }
    };
    switch (press.kind) {
        case KeyPress::Kind::Text: insert(press.text); break;
        case KeyPress::Kind::Backspace:
            if (caret > 0) {
                const std::size_t from = previous(caret);
                text.erase(from, caret - from);
                caret = from;
            }
            break;
        case KeyPress::Kind::Delete:
            if (caret < text.size()) text.erase(caret, next(caret) - caret);
            break;
        case KeyPress::Kind::Left: caret = previous(caret); break;
        case KeyPress::Kind::Right: caret = next(caret); break;
        case KeyPress::Kind::Home: caret = 0; break;
        case KeyPress::Kind::End: caret = text.size(); break;
        case KeyPress::Kind::Paste:
            if (Input* input = app_.input()) {
                std::string pasted = input->clipboardText();
                // One line: a trailing newline is not part of a password.
                if (const std::size_t end = pasted.find_first_of("\r\n"); end != std::string::npos)
                    pasted.resize(end);
                insert(pasted);
            }
            break;
        case KeyPress::Kind::Enter:
            if (characters() >= 8) {
                if (Wifi* wifi = app_.wifi()) wifi->connectTo(prompt_.ssid, text);
                closePrompt();
            }
            break;
        case KeyPress::Kind::Up:
        case KeyPress::Kind::Down:
        case KeyPress::Kind::Tab:
        case KeyPress::Kind::PageUp:
        case KeyPress::Kind::PageDown:
        case KeyPress::Kind::Menu:
        case KeyPress::Kind::Rename:
        case KeyPress::Kind::SelectAll:
        case KeyPress::Kind::Copy:
        case KeyPress::Kind::Cut:
        case KeyPress::Kind::Shortcut:
        case KeyPress::Kind::Other: break;
    }
    requestRedraw();
}

void Panel::advanceAnimations() {
    const auto now = std::chrono::steady_clock::now();
    if (animating_) {
        const float elapsed = std::chrono::duration<float>(now - lastFrame_).count();
        const float seconds = std::min(elapsed, 0.05f) * theme::motionSpeed;
        ui_.advance(seconds);
        slide_.step(seconds);
        page_.step(seconds);
        power_.step(seconds);
        for (Spring& tile : tiles_) tile.step(seconds);
    }
    lastFrame_ = now;
}

// The list or the history, with the scroll position it is at.
NotesView Panel::gatherNotes() {
    NotesView notes;
    Notifications* service = app_.notifications();
    if (!service) return notes;
    notes.history = showHistory_;
    notes.silencedApps.assign(service->mutedApps().begin(), service->mutedApps().end());
    if (notes.silencedApps.empty()) showSilenced_ = false;
    notes.silenced = showSilenced_;
    notes.listed = service->list().size();
    notes.kept = service->history().size();
    notes.scroll = notesScroll_;
    const auto& source = showHistory_ ? service->history() : service->list();
    for (const Notification& note : source) {
        // Measuring wraps the text, so a card is measured once until it changes.
        auto cached = noteViews_.find(note.id);
        if (cached == noteViews_.end() || cached->second.first != service->revision()) {
            cached = noteViews_.insert_or_assign(
                         note.id, std::pair{service->revision(), viewOf(note, app_.renderer())}).first;
        }
        notes.items.push_back(cached->second.second);
    }
    // Old entries go, so the cache does not grow for ever.
    if (noteViews_.size() > 2 * (source.size() + 8)) {
        std::erase_if(noteViews_, [&](const auto& entry) {
            return std::ranges::none_of(source, [&](const Notification& n) { return n.id == entry.first; });
        });
    }
    for (const Notification& note : service->list()) {
        if (service->muted(note.app)) notes.muted.insert(note.app);
    }
    // A group of more than three starts folded to its newest; a click on its heading decides.
    std::map<std::string, std::size_t> counts;
    for (const NotificationView& note : notes.items) ++counts[note.app];
    std::erase_if(groupFolded_, [&](const auto& entry) { return !counts.contains(entry.first); });
    for (const auto& [app, count] : counts) {
        const auto chosen = groupFolded_.find(app);
        if (count > 1 && (chosen != groupFolded_.end() ? chosen->second : count > 3)) notes.folded.insert(app);
    }
    foldedNow_ = notes.folded;
    return notes;
}

// What the panel shows now, and the springs that follow it.
HubState Panel::gather() {
    const auto now = std::chrono::steady_clock::now();
    if (now - uptimeRead_ > 20s) {
        uptime_ = sys::uptimeText();
        uptimeRead_ = now;
    }

    HubState state;
    state.atBottom = app_.atBottom();
    state.user = user_;
    state.uptime = uptime_;
    state.audio = &app_.audio().state();
    if (const std::optional<float> level = app_.brightness(outputName_)) {
        state.backlight = true;
        state.brightness = *level;
    }
    if (const Bluetooth* bluetooth = app_.bluetooth()) state.bluetooth = bluetooth->state();
    state.bluetoothScroll = bluetoothScroll_;
    // A new question starts with an empty field.
    const auto& prompt = state.bluetooth.prompt;
    const std::string asked = prompt.kind == BluetoothState::Prompt::Kind::Enter ? prompt.path : "";
    if (asked != btAsked_) {
        btAsked_ = asked;
        btTyped_.clear();
    }
    state.bluetoothTyped = btTyped_;
    if (const Wifi* wifi = app_.wifi()) state.wifi = wifi->state();
    if (const Links* links = app_.links()) state.links = links->state();
    if (const Drives* drives = app_.drives()) {
        const auto& volumes = drives->volumes();
        for (std::size_t i = 0; i < volumes.size(); ++i) {
            HubState::DriveRow row{volumes[i], driveSize(volumes[i].size), i + 1 == volumes.size() || volumes[i + 1].drive != volumes[i].drive};
            struct statvfs space {};
            if (volumes[i].busy) row.detail = "Working\u2026 do not unplug it";
            else if (volumes[i].locked) row.detail += " \u00b7 encrypted";
            else if (!volumes[i].mount.empty() && statvfs(volumes[i].mount.c_str(), &space) == 0)
                row.detail = driveSize(static_cast<std::uint64_t>(space.f_bavail) * space.f_frsize) + " free of " + row.detail;
            state.drives.push_back(std::move(row));
        }
    }
    state.wifiScroll = wifiScroll_;
    state.wifiPage = subpageIsWifi_;
    state.phonePage = subpageIsPhone_;
    if (const Phone* phone = app_.phone()) state.phone = phone->state();
    state.phoneAsked = phoneAsked_;
    state.prompt = promptView();
    state.night = app_.night().on();
    state.dnd = app_.dnd();
    state.game = app_.gameMode();
    state.gameAuto = app_.gameModeByFullscreen();
    state.caffeine = app_.caffeine();
    state.caffeineAvailable = app_.caffeineAvailable();
    state.notes = gatherNotes();
    if (Settings::get().hubSystem() && isOpen()) {
        app_.sysmon().watch(true);
        state.system = &app_.sysmon().stats();
    }
    if (const Media* media = app_.media()) state.media = media->state();
    if (Lyrics* lyrics = Settings::get().lyricsInPlayers() ? app_.lyrics() : nullptr) {
        state.lyric = lyrics->view(state.media.kaiku, state.media.position, state.media.playing);
    }

    tiles_[0].setTarget((state.wifi.available && state.wifi.enabled) || state.links.wired() ? 1.0f : 0.0f);
    tiles_[1].setTarget(state.bluetooth.available && state.bluetooth.powered ? 1.0f : 0.0f);
    tiles_[2].setTarget(state.dnd ? 1.0f : 0.0f);
    tiles_[3].setTarget(state.night ? 1.0f : 0.0f);
    tiles_[4].setTarget(state.game ? 1.0f : 0.0f);
    tiles_[5].setTarget(state.caffeine ? 1.0f : 0.0f);
    for (int i = 0; i < 6; ++i) state.tiles[i] = tiles_[i].value();

    // The tint and the blurred background follow the cover.
    const Image* art = state.media.art.get();
    const std::uint64_t id = art ? art->id : 0;
    if (id != coverId_) {
        coverId_ = id;
        tint_ = art ? coverTint(*art) : std::nullopt;
        blurred_ = art ? blurredCover(*art) : nullptr;
    }
    state.blurred = blurred_;
    state.tint = tint_;
    if (ui_.scrubbing()) {
        const std::optional<Rect> area = scene_.areaOf({ControlKind::Seek});
        if (area && pointer_ && area->width > theme::sliderHandle) {
            const float along = pointer_->x - area->x - theme::sliderHandle / 2.0f;
            state.scrub = std::clamp(along / (area->width - theme::sliderHandle), 0.0f, 1.0f);
        }
    }

    state.slide = slide_.value();
    state.page = page_.value();
    state.power = power_.value();
    return state;
}

void Panel::draw() {
    if (width_ <= 0 || height_ <= 0) return;  // not configured yet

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
    const HubState state = gather();
    // The first frame must not be a still one: the slide has to start.
    scene_ = layoutHub(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    bluetoothScroll_ = std::clamp(bluetoothScroll_, 0, std::max(0, scene_.hiddenDevicesBt));
    notesScroll_ = std::clamp(notesScroll_, 0, std::max(0, scene_.hiddenNotes));
    setInputRegion();
    syncGrab();
    if (pointer_) {
        const Control under = scene_.controlAt(pointer_->x, pointer_->y);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    const auto resting = [](const Spring& spring) { return spring.resting(); };
    animating_ = ui_.moving() || !resting(slide_) || !resting(page_) || !resting(power_) ||
                 !std::ranges::all_of(tiles_, resting);

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (const Shape& shape : scene_.shapes) renderer.roundedRect(shape.rect, shape.radii, shape.color);
    for (const Wave& w : scene_.waves)
        renderer.wave(w.x, w.y, w.width, w.amplitude, w.wavelength, w.phase, w.thickness, w.color);
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    for (const Layer* layer : {&scene_.status, &scene_.deviceList, &scene_.top}) {
        for (const Shape& shape : layer->shapes)
            renderer.roundedRect(shape.rect, shape.radii, shape.color);
        for (const Wave& w : layer->waves)
            renderer.wave(w.x, w.y, w.width, w.amplitude, w.wavelength, w.phase, w.thickness, w.color);
        for (const Picture& picture : layer->pictures)
            renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity, picture.fill);
        for (const Label& label : layer->labels)
            renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    }
    app_.egl().swap(eglSurface_, {});
    drawn_ = true;
    dirty_ = animating_;
}

void Panel::setInputRegion() {
    wl_region* region = wl_compositor_create_region(app_.compositor());
    // Once it is on its way out, clicks go through to the windows below.
    if (open_) wl_region_add(region, 0, 0, width_, height_);
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

void Panel::onGrabCleared(void* data, hyprland_focus_grab_v1* grab) {
    auto& panel = *static_cast<Panel*>(data);
    hyprland_focus_grab_v1_destroy(grab);
    panel.grab_ = nullptr;
    // Same care as for a bar's popup: not while the pointer is on the panel, and
    // not in the first moments, when the compositor is only settling.
    const bool onPanel = panel.pointer_ && !panel.outsidePanel();
    const bool fresh = std::chrono::steady_clock::now() - panel.grabStart_ < 400ms;
    if (onPanel || fresh || !panel.open_) return;
    panel.closedByClick_ = true;
    panel.close();
}

void Panel::syncGrab() {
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

bool Panel::outsidePanel() const {
    if (!pointer_) return false;
    return std::ranges::none_of(scene_.popupPanels, [&](const Rect& panel) {
        return pointer_->x >= panel.x && pointer_->x < panel.x + panel.width &&
               pointer_->y >= panel.y && pointer_->y < panel.y + panel.height;
    });
}

bool Panel::pointerMoved(float x, float y) {
    pointer_ = Point{x, y};
    const Control control = scene_.controlAt(x, y);
    const bool dragging = ui_.dragged().kind != ControlKind::None;
    if (control == ui_.hovered() && !ui_.scrubbing() && !dragging) return false;
    ui_.hover(control);
    if (dragging) dragSlider();
    requestRedraw();
    return true;
}

void Panel::pointerButton(bool pressed) {
    if (!open_) return;
    if (pressed) {
        const Control& over = ui_.hovered();
        // A click away from the menu only closes the menu.
        if (powerOpen_ && over.kind != ControlKind::PowerAction &&
            over.kind != ControlKind::PowerMenu && over.kind != ControlKind::HubPower) {
            closePower();
            requestRedraw();
            return;
        }
        if (outsidePanel()) {
            closedByClick_ = true;
            close();
            return;
        }
        ui_.press();
        dragSlider();  // a slider jumps to where it is pressed
    } else {
        dragSlider();
        const std::optional<float> seek = sliderFraction({ControlKind::Seek});
        const Control clicked = ui_.release();
        activate(clicked, seek);
    }
    requestRedraw();
}

void Panel::pointerSecondary() {
    if (!open_) return;
    if (ui_.hovered().kind == ControlKind::Mute || ui_.hovered().kind == ControlKind::Level) {
        if (const auto target = audioTarget(ui_.hovered())) app_.audio().toggleMute(*target);
    }
}

void Panel::pointerScrolled(int steps) {
    if (!open_) return;
    const Control& over = ui_.hovered();
    if (over.kind == ControlKind::Level && over.id == "bright") {
        setBrightness(app_.brightness(outputName_).value_or(0) - static_cast<float>(steps) * 0.05f);
        requestRedraw();
        return;
    }
    if (const auto target = audioTarget(over)) {
        app_.audio().step(*target, -steps * Settings::get().volumeStep());
        return;
    }
    const bool onNotes = over.kind == ControlKind::NotificationList ||
                         over.kind == ControlKind::NotificationCard ||
                         over.kind == ControlKind::NotificationDismiss ||
                         over.kind == ControlKind::NotificationAction ||
                         over.kind == ControlKind::NotificationMute ||
                         over.kind == ControlKind::NotificationsSilenced ||
                         over.kind == ControlKind::NotificationGroup ||
                         over.kind == ControlKind::NotificationGroupClear;
    if (!onBluetoothPage_ && onNotes) {
        const int moved = std::clamp(notesScroll_ + steps, 0, std::max(0, scene_.hiddenNotes));
        if (moved != notesScroll_) {
            notesScroll_ = moved;
            requestRedraw();
        }
        return;
    }
    const bool onNetworks = over.kind == ControlKind::WifiList || over.kind == ControlKind::WifiNetwork || over.kind == ControlKind::NetLink ||
                            over.kind == ControlKind::WifiDisconnect ||
                            over.kind == ControlKind::WifiForget || over.kind == ControlKind::WifiField;
    if (onWifiPage_ && onNetworks) {
        const int moved = std::clamp(wifiScroll_ + steps, 0, std::max(0, scene_.hiddenNetworks));
        if (moved != wifiScroll_) {
            wifiScroll_ = moved;
            requestRedraw();
        }
        return;
    }
    if (onBluetoothPage_ && (over.kind == ControlKind::BluetoothList ||
                             over.kind == ControlKind::BluetoothDevice ||
                             over.kind == ControlKind::BluetoothDisconnect)) {
        const int moved = std::clamp(bluetoothScroll_ + steps, 0, std::max(0, scene_.hiddenDevicesBt));
        if (moved != bluetoothScroll_) {
            bluetoothScroll_ = moved;
            requestRedraw();
        }
    }
}

void Panel::pointerLeft() {
    pointer_.reset();
    ui_.leave();
    requestRedraw();
}

std::optional<float> Panel::sliderFraction(const Control& slider) const {
    const std::optional<Rect> area = scene_.areaOf(slider);
    if (!area || !pointer_ || area->width <= theme::sliderHandle) return std::nullopt;
    const float along = pointer_->x - area->x - theme::sliderHandle / 2.0f;
    return std::clamp(along / (area->width - theme::sliderHandle), 0.0f, 1.0f);
}

void Panel::dragSlider() {
    const Control slider = ui_.dragged();
    const std::optional<float> level = sliderFraction(slider);
    if (!level) return;
    if (slider.id == "bright") {
        setBrightness(*level);
    } else if (const auto target = audioTarget(slider)) {
        app_.audio().setLevel(*target, *level);
    }
}

void Panel::setBrightness(float value) { app_.setBrightness(outputName_, value); }

void Panel::phoneAction(const std::string& id) {
    Phone* phone = app_.phone();
    const std::size_t colon = id.find(':');
    if (!phone || colon == std::string::npos) return;
    const std::string verb = id.substr(0, colon), device = id.substr(colon + 1);
    const std::string asked = std::exchange(phoneAsked_, "");
    if (verb == "pair") phone->pair(device);
    if (verb == "accept") phone->accept(device);
    if (verb == "cancel") phone->cancel(device);
    if (verb == "ring") phone->ring(device);
    if (verb == "clipboard") phone->sendClipboard(device);
    if (verb == "unpair") {
        if (asked == device) phone->unpair(device);
        else phoneAsked_ = device;
    }
    // A dialog or a window comes next, and the panel would be in its way.
    if (verb == "files") {
        phone->chooseFiles(device);
        close();
    }
    if (verb == "browse") {
        phone->browse(device);
        close();
    }
}

void Panel::activate(const Control& clicked, std::optional<float> seek) {
    Bluetooth* bluetooth = app_.bluetooth();
    Media* media = app_.media();
    switch (clicked.kind) {
        case ControlKind::Mute:
            if (const auto target = audioTarget(clicked)) app_.audio().toggleMute(*target);
            break;
        case ControlKind::HubSettings: app_.defer([&app = app_] { app.openSettings(); }); break;
        case ControlKind::HubWallpaper: app_.openSwitcher(outputName_); break;
        case ControlKind::HubLock:
            close();
            app_.lockSoon();  // the panel is deleted by the lock, so not from here
            break;
        case ControlKind::HubPower:
            powerOpen_ = !powerOpen_;
            power_.setTarget(powerOpen_ ? 1.0f : 0.0f);
            break;
        case ControlKind::PowerAction:
            if (clicked.id == "logout") sys::logout();
            if (clicked.id == "reboot") sys::reboot();
            if (clicked.id == "poweroff") sys::powerOff();
            close();
            break;
        case ControlKind::Tile:
            if (clicked.id == "bluetooth") showPage(Page::Bluetooth);
            if (clicked.id == "wifi" && ((app_.wifi() && app_.wifi()->state().available) || (app_.links() && !app_.links()->state().links.empty())))
                showPage(Page::Wifi);
            if (clicked.id == "dnd") app_.setDnd(!app_.dnd());
            if (clicked.id == "night") app_.toggleNight();
            if (clicked.id == "game") app_.toggleGameMode(false);
            if (clicked.id == "caffeine" && app_.caffeineAvailable()) app_.toggleCaffeine(false);
            break;
        case ControlKind::Back: showPage(Page::Main); break;
        case ControlKind::WifiPower:
            if (Wifi* wifi = app_.wifi()) wifi->setEnabled(!wifi->state().enabled);
            closePrompt();
            break;
        case ControlKind::WifiScan:
            if (Wifi* wifi = app_.wifi()) wifi->rescan();
            break;
        case ControlKind::WifiNetwork:
            if (Wifi* wifi = app_.wifi()) {
                const WifiState state = wifi->state();
                for (const WifiState::Network& network : state.networks) {
                    if (network.ssid != clicked.id) continue;
                    if (prompt_.open && prompt_.ssid == network.ssid) {
                        closePrompt();  // the head of the open card closes it
                    } else if (network.active || network.busy) {
                        closePrompt();
                    } else if (network.security == WifiState::Security::Password && !network.saved) {
                        closePrompt();
                        prompt_.open = true;
                        prompt_.ssid = network.ssid;
                        // The card goes to the top, where there is room for it.
                        for (std::size_t i = 0; i < state.networks.size(); ++i)
                            if (state.networks[i].ssid == network.ssid)
                                wifiScroll_ = static_cast<int>(i + (app_.links() ? app_.links()->state().links.size() : 0));
                    } else {
                        closePrompt();
                        wifi->connectTo(network.ssid, {});
                    }
                }
            }
            break;
        case ControlKind::NetLink:
            closePrompt();
            if (Links* links = app_.links()) links->toggle(clicked.id);
            break;
        case ControlKind::PhoneCard:
            showPage(Page::Phone);
            // With something in view already it is not disturbed: announcing again makes some versions lose devices.
            if (Phone* phone = app_.phone(); phone && phone->state().devices.empty()) phone->refresh();
            break;
        case ControlKind::PhoneRefresh:
            if (Phone* phone = app_.phone()) phone->refresh();
            break;
        case ControlKind::PhoneAction: phoneAction(clicked.id); break;
        case ControlKind::DriveOpen:
            if (Drives* drives = app_.drives()) drives->open(clicked.id);
            break;
        case ControlKind::DriveEject:
            if (Drives* drives = app_.drives()) drives->eject(clicked.id);
            break;
        case ControlKind::WifiDisconnect:
            if (Wifi* wifi = app_.wifi()) wifi->disconnect();
            break;
        case ControlKind::WifiForget:
            if (Wifi* wifi = app_.wifi()) wifi->forget(clicked.id);
            break;
        case ControlKind::WifiReveal: prompt_.revealed = !prompt_.revealed; break;
        case ControlKind::WifiCancel: closePrompt(); break;
        case ControlKind::WifiConnect: typed({KeyPress::Kind::Enter, {}, false, false}); break;
        case ControlKind::NotificationsSilenced:
            showSilenced_ = !showSilenced_;
            showHistory_ = false;
            notesScroll_ = 0;
            break;
        case ControlKind::NotificationsHistory:
            // Back from the silenced list goes to the notifications, not on to the history.
            if (showSilenced_) {
                showSilenced_ = false;
                notesScroll_ = 0;
                break;
            }
            showHistory_ = !showHistory_;
            notesScroll_ = 0;
            break;
        case ControlKind::NotificationsClear:
            if (Notifications* service = app_.notifications()) {
                if (showHistory_) {
                    service->clearHistory();
                } else {
                    service->dismissAll();
                }
            }
            notesScroll_ = 0;
            app_.notificationsChanged();
            break;
        case ControlKind::NotificationGroupClear:
            if (Notifications* service = app_.notifications()) service->dismissApp(clicked.id);
            app_.notificationsChanged();
            break;
        case ControlKind::NotificationGroup:
            groupFolded_[clicked.id] = !foldedNow_.contains(clicked.id);
            notesScroll_ = 0;
            requestRedraw();
            break;
        case ControlKind::NotificationMute:
            if (Notifications* service = app_.notifications())
                service->setMuted(clicked.id, !service->muted(clicked.id));
            app_.notificationsChanged();
            break;
        case ControlKind::NotificationDismiss:
            if (Notifications* service = app_.notifications()) {
                service->dismiss(static_cast<std::uint32_t>(std::strtoul(clicked.id.c_str(), nullptr, 10)));
            }
            app_.notificationsChanged();
            break;
        case ControlKind::NotificationCard:
        case ControlKind::NotificationAction: {
            Notifications* service = app_.notifications();
            if (!service) break;
            const auto id = static_cast<std::uint32_t>(std::strtoul(clicked.id.c_str(), nullptr, 10));
            const std::size_t colon = clicked.id.find(':');
            service->invoke(id, colon == std::string::npos ? "default" : clicked.id.substr(colon + 1));
            app_.notificationsChanged();
            // The app was asked to come forward; the panel steps aside.
            close();
            break;
        }
        case ControlKind::BluetoothPower:
            if (bluetooth) bluetooth->setPowered(!bluetooth->state().powered);
            break;
        case ControlKind::BluetoothScan:
            if (bluetooth) bluetooth->setScanning(!bluetooth->state().discovering);
            break;
        case ControlKind::BluetoothDevice:
            if (!bluetooth) break;
            for (const BluetoothState::Device& device : bluetooth->state().devices) {
                if (device.path != clicked.id) continue;
                if (device.paired) {
                    bluetooth->toggle(device.path);
                } else {
                    bluetooth->pair(device.path);
                }
            }
            break;
        case ControlKind::BluetoothDisconnect:
            if (bluetooth) bluetooth->toggle(clicked.id);
            break;
        case ControlKind::BluetoothAccept: answerBluetooth(true); break;
        case ControlKind::BluetoothReject: answerBluetooth(false); break;
        default: break;
    }
    if (!media) return;
    switch (clicked.kind) {
        case ControlKind::Previous: media->previous(); break;
        case ControlKind::Play: media->playPause(); break;
        case ControlKind::Next: media->next(); break;
        case ControlKind::Player: media->select(clicked.id); break;
        case ControlKind::Shuffle: media->toggleShuffle(); break;
        case ControlKind::Repeat: media->cycleRepeat(); break;
        case ControlKind::Seek:
            if (seek) media->seek(*seek);
            break;
        default: break;
    }
}

void Panel::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    requestRedraw();
}

void Panel::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                        std::uint32_t width, std::uint32_t height) {
    auto& panel = *static_cast<Panel*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    panel.width_ = width ? static_cast<int>(width) : static_cast<int>(hubSurfaceWidth);
    panel.height_ = height ? static_cast<int>(height) : 600;
    panel.animating_ = true;  // so the slide starts from the first frame
    panel.lastFrame_ = std::chrono::steady_clock::now();
    panel.draw();
}

void Panel::onClosed(void* data, zwlr_layer_surface_v1*) {
    // The compositor took the surface away: slide out is moot.
    auto& panel = *static_cast<Panel*>(data);
    panel.open_ = false;
    panel.slide_.jump(0.0f);
    panel.slide_.setTarget(0.0f);
    panel.drawn_ = true;
    panel.app_.panelChanged();
}

void Panel::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& panel = *static_cast<Panel*>(data);
    if (!panel.fractionalScale_) panel.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Panel::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Panel*>(data)->setScale(scale120);
}

void Panel::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& panel = *static_cast<Panel*>(data);
    wl_callback_destroy(callback);
    panel.frame_ = nullptr;
    if (panel.dirty_) panel.draw();
}
