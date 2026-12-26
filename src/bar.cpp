#include "bar.hpp"

#include "calendar.hpp"
#include <format>
#include <wayland-egl.h>

#include <algorithm>
#include <charconv>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <stdexcept>

#include "app.hpp"
#include "clock.hpp"
#include "config.hpp"
#include "settings.hpp"

Bar::Bar(App& app, Output& output) : app_(app), output_(output) {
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
        app_.layerShell(), surface_, output_.handle, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "newshell");
    zwlr_layer_surface_v1_add_listener(layerSurface_, &layerListener, this);

    const bool bottom = app_.atBottom();
    const std::uint32_t edge = bottom ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM
                                      : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP;
    zwlr_layer_surface_v1_set_anchor(layerSurface_,
                                     edge | ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT |
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    // Width 0 means "stretch between the left and right anchors".
    zwlr_layer_surface_v1_set_size(layerSurface_, 0, theme::surfaceHeight);
    zwlr_layer_surface_v1_set_margin(layerSurface_,
                                     bottom ? 0 : theme::barMargin, theme::barMargin,
                                     bottom ? theme::barMargin : 0, theme::barMargin);
    // Space reserved so windows don't overlap the pills; popups draw over the
    // windows. The compositor adds the edge margin on top of this by itself.
    zwlr_layer_surface_v1_set_exclusive_zone(layerSurface_, theme::barHeight);

    // The first commit carries no buffer; the compositor replies with configure.
    wl_surface_commit(surface_);
}

Bar::~Bar() {
    if (grab_) hyprland_focus_grab_v1_destroy(grab_);
    if (frame_) wl_callback_destroy(frame_);
    if (eglSurface_ != EGL_NO_SURFACE) app_.egl().destroySurface(eglSurface_);
    if (window_) wl_egl_window_destroy(window_);
    if (fractionalScale_) wp_fractional_scale_v1_destroy(fractionalScale_);
    if (viewport_) wp_viewport_destroy(viewport_);
    if (layerSurface_) zwlr_layer_surface_v1_destroy(layerSurface_);
    if (surface_) wl_surface_destroy(surface_);
}

void Bar::requestRedraw() {
    wholeFrame_ = true;
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Bar::levelsChanged() {
    if (scene_.meters.empty()) return;  // no visualizer on this bar
    if (frame_) {
        dirty_ = true;
    } else {
        draw();
    }
}

void Bar::draw() {
    if (width_ <= 0 || height_ <= 0) return;  // not configured yet

    // Buffer size in real pixels, rounded half up as fractional-scale requires.
    int bufferWidth = static_cast<int>((std::int64_t{width_} * scale120_ + 60) / 120);
    int bufferHeight = static_cast<int>((std::int64_t{height_} * scale120_ + 60) / 120);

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
        // Resize before making the surface current: the driver may pick the
        // next buffer then, and it must already have the new size.
        wl_egl_window_resize(window_, bufferWidth, bufferHeight, 0, 0);
    }
    app_.egl().makeCurrent(eglSurface_);

    static const wl_callback_listener frameListener = {.done = onFrame};
    if (frame_) wl_callback_destroy(frame_);
    frame_ = wl_surface_frame(surface_);
    wl_callback_add_listener(frame_, &frameListener, this);
    dirty_ = false;

    advanceAnimations();
    ui_.setWorkspaces(app_.workspacesOn(output_.name));
    updateWindow();
    const Media* media = app_.media();
    const AudioState& audio = app_.audio().state();
    updateAppIcons(audio);
    std::map<std::uint32_t, std::shared_ptr<const Image>> appIcons = appIconCache_;
    ui_.setApps(static_cast<int>(audio.apps.size()), theme::audioAppsShown);
    ui_.setHubOpen(app_.panelOpenOn(output_.name));
    const TrayMenu* menu = updateTray();
    MediaState mediaState = media ? media->state() : MediaState{};
    // The cover's colours and its blurred copy follow the cover.
    if (Settings::get().mediaArtBackground()) {
        const Image* art = mediaState.art.get();
        const std::uint64_t id = art ? art->id : 0;
        if (id != coverId_) {
            coverId_ = id;
            tint_ = art ? coverTint(*art) : std::nullopt;
            blurred_ = art ? blurredCover(*art) : nullptr;
        }
    }
    LyricList lyrics;
    if (Lyrics* source = app_.lyrics()) {
        lyrics = source->list(mediaState.kaiku, mediaState.position, mediaState.playing);
    }
    const bool inBar = Settings::get().lyricsInBar() && lyrics.lines && lyrics.lines->synced &&
                       lyrics.index >= 0 && !lyrics.current.text.empty() && mediaState.playing;
    wordTimed_ = lyrics.lines && lyrics.lines->wordSynced;
    // A line that does not fit the pill is cut at a word into parts that follow each other:
    // by the sung words when the lyrics are word timed, else by how far into the line the song is.
    std::string pillText = inBar ? lyrics.current.text : std::string{};
    std::size_t pillLit = lyrics.current.litBytes;
    bool paged = false;
    if (inBar) {
        const Renderer& measure = app_.renderer();
        const float room = pillLyricRoom;
        const std::string whole = lyrics.current.text;
        std::vector<std::pair<std::size_t, std::size_t>> parts;  // byte ranges
        std::size_t from = 0;
        while (from < whole.size()) {
            std::size_t end = from, best = from;
            while (end < whole.size()) {
                const std::size_t space = whole.find(' ', end + 1);
                const std::size_t stop = space == std::string::npos ? whole.size() : space;
                if (best > from && measure.textWidth(whole.substr(from, stop - from), pillTitleStyle()) > room) break;
                best = end = stop;
                if (stop == whole.size()) break;
            }
            parts.emplace_back(from, best);
            from = best;
            while (from < whole.size() && whole[from] == ' ') ++from;
        }
        if (parts.size() > 1) {
            paged = true;
            std::size_t page = 0;
            if (lyrics.current.wordLit) {
                while (page + 1 < parts.size() && parts[page].second <= lyrics.current.litBytes) ++page;
            } else {
                const auto& times = lyrics.lines->time;
                const auto at = static_cast<std::size_t>(lyrics.index);
                const double start = times[at];
                const double length = at + 1 < times.size() ? times[at + 1] - start : 6000.0;
                const double fraction = std::clamp((mediaState.position * 1000.0 - start) / std::max(length, 1.0), 0.0, 0.999);
                const double reached = fraction * static_cast<double>(whole.size());
                while (page + 1 < parts.size() && static_cast<double>(parts[page].second) <= reached) ++page;
            }
            const auto [a, z] = parts[page];
            pillText = whole.substr(a, z - a);
            pillLit = lyrics.current.litBytes <= a ? 0 : std::min(lyrics.current.litBytes - a, z - a);
        }
    }
    pillWords_ = inBar && (lyrics.current.wordLit || paged);
    const bool room = Settings::get().lyricsInBar() && lyrics.lines && lyrics.lines->synced;
    ui_.setLyricGrow(room ? pillLyricGrow : 0.0f);
    const std::string shownTitle = inBar ? pillText : mediaState.available ? mediaState.title : "Nothing playing";
    const float titleWidth = app_.renderer().textWidth(shownTitle, pillTitleStyle());
    ui_.setLyrics(lyrics.lines != nullptr);
    const bool lyricsBig = width_ >= static_cast<int>(lyricRoomyBar);
    if (lyrics.lines) {
        if (lyricRowsId_ != lyrics.lines->id || lyricRowsRoman_ != Settings::get().lyricsRoman() || lyricRowsBig_ != lyricsBig) {
            lyricRows_ = measureLyrics(app_.renderer(), *lyrics.lines, lyricWidth(lyricsBig), false, Settings::get().lyricsRoman());
            lyricRowsId_ = lyrics.lines->id;
            lyricRowsRoman_ = Settings::get().lyricsRoman();
            lyricRowsBig_ = lyricsBig;
        }
        ui_.setLyricIndex(static_cast<float>(lyrics.index), lyrics.lines->id);
    }
    // Dots in the month, and a day's events, while the calendar can be seen.
    const bool calendarOpen = ui_.clockPopup() > 0.01f && app_.agenda();
    const bool agendaOpen = calendarOpen && ui_.agenda() > 0.001f;
    const std::vector<std::vector<int>>* marks =
        calendarOpen ? &app_.agenda()->marks(calendar::month(Clock::today(), ui_.monthOffset()).weeks[0].days[0].date) : nullptr;
    const auto measured = [&](BarState::InUse use) {
        if (use.shown) use.width = app_.renderer().textWidth(use.names, privacyStyle());
        return use;
    };
    const BarState state{.time = Clock::format(theme::clockFormat),
                         .weekday = Clock::format(theme::weekdayFormat),
                         .date = Clock::format(theme::dateFormat),
                         .shortDate = Clock::format(theme::barDateFormat),
                         .today = Clock::today(),
                         .weather = app_.weatherView(),
                         .marks = marks,
                         .agenda = agendaOpen ? app_.agendaView(ui_.agendaDay()) : AgendaView{},
                         .atBottom = app_.atBottom(),
                         .media = std::move(mediaState),
                         .unread = app_.notifications() ? static_cast<int>(app_.notifications()->list().size()) : 0,
                         .dnd = app_.dnd(),
                         .recording = app_.recordingSeconds(),
                         .microphone = measured(app_.microphone()),
                         .camera = measured(app_.camera()),
                         .scrub = ui_.scrubbing() ? seekFraction() : std::nullopt,
                         .levels = app_.levels(),
                         .audio = &audio,
                         .power = updatePower(),
                         .appIcons = std::move(appIcons),
                         .menu = menu,
                         .lyrics = std::move(lyrics),
                         .lyricRows = lyricRows_,
                         .lyricsInBar = inBar,
                         .pillLyric = pillText,
                         .pillLit = pillLit,
                         .blurred = Settings::get().mediaArtBackground() ? blurred_ : nullptr,
                         .tint = Settings::get().mediaArtBackground() ? tint_ : std::nullopt,
                         .lyricsBig = lyricsBig,
                         .lyricsRoom = room,
                         .titleWidth = titleWidth};
    ui_.setPlaying(state.media.playing);
    ui_.setMediaPresent(state.media.available);
    ui_.setVisualizer(state.levels && state.media.available);
    const std::vector<Rect> metersBefore = std::move(scene_.meters);
    scene_ = layoutBar(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    syncPopup();
    setInputRegion();
    // Shapes move while animating, possibly under a pointer that does not.
    if (pointer_) {
        const Control under = scene_.controlAt(pointer_->x, pointer_->y);
        if (under != ui_.hovered()) {
            ui_.hover(under);
            if (app_.input()) app_.input()->updateCursor();
        }
    }
    animating_ = ui_.moving();

    Renderer& renderer = app_.renderer();
    renderer.begin(width_, height_, bufferWidth, bufferHeight);
    for (std::size_t i = 0; i <= scene_.shapes.size(); ++i) {
        if (scene_.backdrop && i == std::min(scene_.backdropAt, scene_.shapes.size())) {
            renderer.picture(scene_.backdropRect, scene_.backdropRadius, *scene_.backdrop, scene_.backdropOpacity, true);
            theme::Color shade = scene_.backdropShade;
            shade.a *= scene_.backdropOpacity;
            renderer.roundedRect(scene_.backdropRect, scene_.backdropRadius, shade);
        }
        if (i < scene_.shapes.size()) renderer.roundedRect(scene_.shapes[i].rect, scene_.shapes[i].radii, scene_.shapes[i].color);
    }
    for (const Picture& picture : scene_.pictures)
        renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity);
    for (const Label& label : scene_.labels)
        renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    for (const Layer* layer : {&scene_.status, &scene_.deviceList, &scene_.top}) {
        for (const Shape& shape : layer->shapes)
            renderer.roundedRect(shape.rect, shape.radii, shape.color);
        for (const Picture& picture : layer->pictures)
            renderer.picture(picture.rect, picture.radius, *picture.image, picture.opacity);
        for (const Label& label : layer->labels)
            renderer.text(label.box, label.text, label.style, label.opacity, label.alignLeft);
    }

    // Telling the compositor that only the bars changed saves it work.
    std::vector<EGLint> damage;
    if (!wholeFrame_ && !animating_) {
        damage = meterDamage(metersBefore, bufferWidth, bufferHeight);
    }
    app_.egl().swap(eglSurface_, damage);  // also commits the surface
    // While something moves, draw again at the next frame callback.
    dirty_ = animating_;
    wholeFrame_ = animating_;
}

const TrayMenu* Bar::updateTray() {
    Tray* tray = app_.tray();
    if (!tray) return nullptr;
    const std::vector<TrayItem> items = tray->items();
    ui_.setTray(items);
    for (const TrayItem& item : items) {
        if (item.key == clickedItem_ && item.menuOnly) {
            ui_.openMenu(item.key);
            clickedItem_.clear();
        }
    }

    // Tell apps when their menus and submenus open and close.
    const std::string open = ui_.menuOpen() ? ui_.menuItem() : std::string();
    if (open != shownMenu_) {
        if (!shownMenu_.empty()) tray->closeMenu(shownMenu_);
        if (!open.empty()) tray->openMenu(open);
        shownMenu_ = open;
        shownPath_.clear();
    }
    if (!open.empty() && ui_.menuPath() != shownPath_) {
        const std::vector<int>& path = ui_.menuPath();
        if (path.size() > shownPath_.size()) {
            tray->openMenu(open, path.back());
        } else if (!shownPath_.empty()) {
            tray->closeMenu(open, shownPath_.back());
        }
        shownPath_ = path;
    }

    // Still drawn while the popup closes.
    if (!ui_.menuOpen() && ui_.trayPopup() <= 0) return nullptr;
    const TrayMenu* menu = tray->menu(ui_.menuItem());
    if (menu && menu->loaded) ui_.trimMenuPath(trayMenuDepth(menu, ui_.menuPath()));
    ui_.setMenuHeight(trayMenuHeight(menu, ui_.menuPath()));
    return menu;
}

std::vector<EGLint> Bar::meterDamage(const std::vector<Rect>& before, int bufferWidth,
                                     int bufferHeight) const {
    const float scaleX = static_cast<float>(bufferWidth) / width_;
    const float scaleY = static_cast<float>(bufferHeight) / height_;
    std::vector<EGLint> rects;  // x, y, width, height, counted from the bottom
    for (const std::vector<Rect>* meters : {&before, &scene_.meters}) {
        for (const Rect& meter : *meters) {
            // A pixel to spare for the soft edges.
            const int left = static_cast<int>(std::floor(meter.x * scaleX)) - 1;
            const int right = static_cast<int>(std::ceil((meter.x + meter.width) * scaleX)) + 1;
            const int top = static_cast<int>(std::floor(meter.y * scaleY)) - 1;
            const int bottom = static_cast<int>(std::ceil((meter.y + meter.height) * scaleY)) + 1;
            rects.insert(rects.end(), {left, bufferHeight - bottom, right - left, bottom - top});
        }
    }
    return rects;
}

void Bar::advanceAnimations() {
    const auto now = std::chrono::steady_clock::now();
    if (animating_) {
        // Capped so a stalled or hidden monitor does not make motion jump.
        const float elapsed = std::chrono::duration<float>(now - lastFrame_).count();
        ui_.advance(std::min(elapsed, 0.05f) * theme::motionSpeed);
    }
    lastFrame_ = now;
}

bool Bar::pointerMoved(float x, float y) {
    pointer_ = Point{x, y};
    const Rect& dots = scene_.workspacePill;
    const bool overDots = dots.width > 0 && x >= dots.x && x < dots.x + dots.width && y >= dots.y && y < dots.y + dots.height;
    if (ui_.setWorkspaceHover(overDots)) requestRedraw();
    const Control control = scene_.controlAt(x, y);
    // While dragging along the progress bar or a slider, every movement counts.
    const bool dragging = ui_.dragged().kind != ControlKind::None;
    if (control == ui_.hovered() && !ui_.scrubbing() && !dragging) return false;
    ui_.hover(control);
    if (dragging) dragVolume();
    requestRedraw();
    return true;
}

// Whether a popup is open and the pointer is not over it.
bool Bar::outsidePopup() const {
    if (!ui_.popupOpen() || !pointer_) return false;
    return std::ranges::none_of(scene_.popupPanels, [&](const Rect& panel) {
        return pointer_->x >= panel.x && pointer_->x < panel.x + panel.width &&
               pointer_->y >= panel.y && pointer_->y < panel.y + panel.height;
    });
}

void Bar::dismiss() {
    if (!ui_.popupOpen()) return;
    ui_.closePopup();
    requestRedraw();
}

void Bar::pointerButton(bool pressed) {
    if (pressed) {
        clickedItem_.clear();
        // A click beside the popup closes it. On empty space that is all it does;
        // on a button, the button also gets the click.
        if (outsidePopup()) {
            const bool empty = !isClickable(ui_.hovered());
            ui_.closePopup();
            if (empty) {
                requestRedraw();
                return;
            }
        }
        ui_.press();
        dragVolume();  // a slider jumps to where it is pressed
    } else {
        dragVolume();
        const std::optional<float> seek = seekFraction();
        activate(ui_.release(), seek);
    }
    requestRedraw();
}

// A right click opens a tray icon's menu, and mutes a volume.
void Bar::pointerSecondary() {
    const Control& over = ui_.hovered();
    clickedItem_.clear();
    if (outsidePopup()) {
        ui_.closePopup();
        requestRedraw();
        if (!isClickable(over)) return;
    }
    if (over.kind == ControlKind::TrayIcon) {
        for (const TrayView& view : ui_.tray()) {
            if (view.item.key != over.id) continue;
            if (view.item.hasMenu) {
                toggleMenu(over.id);
            } else if (app_.tray()) {
                app_.tray()->contextMenu(over.id);
            }
            break;
        }
        requestRedraw();
        return;
    }
    if (over.kind == ControlKind::DeviceMenu) return;
    if (const std::optional<AudioTarget> target = audioTarget(over)) {
        app_.audio().toggleMute(*target);
    }
}

void Bar::pointerMiddle() {
    const Control& over = ui_.hovered();
    if (outsidePopup()) {
        ui_.closePopup();
        requestRedraw();
        if (!isClickable(over)) return;
    }
    if (over.kind == ControlKind::TrayIcon && app_.tray()) {
        app_.tray()->secondaryActivate(over.id);
    }
}

void Bar::toggleMenu(const std::string& key) {
    if (ui_.menuOpen() && ui_.menuItem() == key) {
        ui_.closeMenu();
    } else {
        ui_.openMenu(key);
    }
}

// A left click on a tray icon.
void Bar::activateTray(const std::string& key) {
    for (const TrayView& view : ui_.tray()) {
        if (view.item.key != key) continue;
        if (view.item.menuOnly) {
            toggleMenu(key);
        } else if (app_.tray()) {
            ui_.closeMenu();
            app_.tray()->activate(key);
            clickedItem_ = key;
        }
        return;
    }
}

void Bar::dragVolume() {
    const Control slider = ui_.dragged();
    const std::optional<float> level = sliderFraction(slider);
    const std::optional<AudioTarget> target = audioTarget(slider);
    if (level && target) app_.audio().setLevel(*target, *level);
}

// Does what a click on a control asks for.
void Bar::activate(const Control& clicked, std::optional<float> seek) {
    if (clicked.kind == ControlKind::Clock && app_.agenda()) app_.agenda()->update(true);  // files that changed
    if (clicked.kind == ControlKind::AgendaRemove && app_.agenda()) app_.agenda()->remove(clicked.id);
    if (clicked.kind == ControlKind::AgendaAdd) {
        const std::chrono::year_month_day day{std::chrono::sys_days{std::chrono::days{ui_.agendaDay()}}};
        const std::string words = std::format(":event {}.{}.{}", static_cast<unsigned>(day.day()), static_cast<unsigned>(day.month()),
                                              day.year() == Clock::today().year() ? "" : std::to_string(static_cast<int>(day.year())));
        app_.defer([&app = app_, output = output_.name, words] { app.openLauncher(output, words); });
    }
    if (clicked.kind == ControlKind::Workspace) app_.focusWorkspace(clicked.id);
    if (clicked.kind == ControlKind::Hub) app_.togglePanel(output_);
    if (clicked.kind == ControlKind::Recording) app_.stopRecording();
    if (clicked.kind == ControlKind::Battery) app_.power().update(true);  // fresh numbers on opening
    if (clicked.kind == ControlKind::PowerProfile) app_.power().setProfile(clicked.id);
    if (clicked.kind == ControlKind::OutputDevice) app_.audio().useOutput(clicked.id);
    if (clicked.kind == ControlKind::InputDevice) app_.audio().useInput(clicked.id);
    if (clicked.kind == ControlKind::Mute) {
        if (const auto target = audioTarget(clicked)) app_.audio().toggleMute(*target);
    }

    if (clicked.kind == ControlKind::TrayIcon) activateTray(clicked.id);
    if (clicked.kind == ControlKind::TrayEntry && app_.tray()) {
        int entry = 0;
        std::from_chars(clicked.id.data(), clicked.id.data() + clicked.id.size(), entry);
        app_.tray()->choose(ui_.menuItem(), entry);
        ui_.closeMenu();
    }

    Media* media = app_.media();
    if (!media) return;
    switch (clicked.kind) {
        case ControlKind::Previous: media->previous(); break;
        case ControlKind::Play: media->playPause(); break;
        case ControlKind::Next: media->next(); break;
        case ControlKind::Shuffle: media->toggleShuffle(); break;
        case ControlKind::Repeat: media->cycleRepeat(); break;
        case ControlKind::Player: media->select(clicked.id); break;
        case ControlKind::Seek:
            if (seek) media->seek(*seek);
            break;
        case ControlKind::LyricLine: {
            // A click on a line jumps the song to where it starts.
            std::size_t line = 0;
            std::from_chars(clicked.id.data(), clicked.id.data() + clicked.id.size(), line);
            Lyrics* source = app_.lyrics();
            const double length = media->state().length;
            const LyricList list = source ? source->list(true, 0, false) : LyricList{};
            if (list.lines && line < list.lines->time.size() && length > 0) {
                media->seek(std::clamp(list.lines->time[line] / 1000.0 / length, 0.0, 1.0));
                ui_.resyncLyrics();  // follow the song again at once
            }
            break;
        }
        case ControlKind::LyricSync: ui_.resyncLyrics(); break;
        case ControlKind::Cover:
        case ControlKind::Title:
            if (ui_.mediaOpen()) media->syncPosition();
            break;
        default: break;
    }
}

std::optional<float> Bar::seekFraction() const {
    return sliderFraction({ControlKind::Seek});
}

std::optional<float> Bar::sliderFraction(const Control& slider) const {
    const std::optional<Rect> area = scene_.areaOf(slider);
    if (!area || !pointer_ || area->width <= theme::sliderHandle) return std::nullopt;
    // The handle's centre travels from half a handle in to half a handle short.
    const float along = pointer_->x - area->x - theme::sliderHandle / 2.0f;
    return std::clamp(along / (area->width - theme::sliderHandle), 0.0f, 1.0f);
}

// The wheel moves lists, changes volumes and pages through months, depending on
// what it is over. Over a tray icon the app decides.
void Bar::pointerScrolled(int steps) {
    const Control& over = ui_.hovered();
    if (over.kind == ControlKind::TrayIcon) {
        if (app_.tray()) app_.tray()->scroll(over.id, -steps);
        return;
    }
    if (over.kind == ControlKind::TrayList || over.kind == ControlKind::TrayEntry ||
        over.kind == ControlKind::TraySubmenu || over.kind == ControlKind::TrayBack) {
        if (ui_.scrollMenu(steps, scene_.hiddenEntries)) requestRedraw();
        return;
    }
    if (over.kind == ControlKind::LyricLine || over.kind == ControlKind::LyricList || over.kind == ControlKind::LyricSync) {
        ui_.scrollLyrics(static_cast<float>(steps) * 48.0f, scene_.lyricLeast, scene_.lyricMost);
        requestRedraw();
        return;
    }
    const std::optional<AudioTarget> target = audioTarget(over);
    const bool onList = over.kind == ControlKind::DeviceList ||
                        over.kind == ControlKind::OutputDevice ||
                        over.kind == ControlKind::InputDevice;
    // A long app list scrolls, except where the wheel is on a slider.
    const bool onApps = over.kind == ControlKind::AppList ||
                        (target && target->kind == AudioTarget::Kind::App &&
                         over.kind != ControlKind::Level);
    bool changed = false;
    if (onList) {
        changed = ui_.scrollDevices(steps, scene_.hiddenDevices);
    } else if (onApps && scene_.hiddenApps > 0) {
        changed = ui_.scrollApps(steps, scene_.hiddenApps);
    } else if (target) {
        app_.audio().step(*target, -steps * Settings::get().volumeStep());
    } else if (ui_.agendaOpen()) {
        changed = ui_.scrollAgenda(steps, scene_.hiddenEvents);
    } else {
        changed = ui_.scroll(steps);
    }
    if (changed) requestRedraw();
}

void Bar::pointerLeft() {
    pointer_.reset();
    ui_.setWorkspaceHover(false);
    ui_.leave();
    requestRedraw();
}

namespace {

std::string lowered(std::string text) {
    for (char& c : text) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return text;
}

int parentOf(int pid) {
    std::FILE* file = std::fopen(("/proc/" + std::to_string(pid) + "/stat").c_str(), "rb");
    if (!file) return 0;
    char text[512];
    const std::size_t got = std::fread(text, 1, sizeof text - 1, file);
    std::fclose(file);
    text[got] = '\0';
    const char* close = std::strrchr(text, ')');
    int parent = 0;
    char state = 0;
    if (!close || std::sscanf(close + 1, " %c %d", &state, &parent) != 2) return 0;
    return parent;
}

// The window an audio stream most likely belongs to: the one of its process or of a program
// that started it, else one whose class or title carries the app's name.
// Letters and digits only, lower case, without a ".exe": "BloonsTD6.exe" and "Bloons TD 6" both
// come out as something the other contains.
std::string squashed(std::string text) {
    text = lowered(std::move(text));
    if (text.ends_with(".exe")) text.resize(text.size() - 4);
    std::string kept;
    for (const char c : text)
        if (std::isalnum(static_cast<unsigned char>(c))) kept += c;
    return kept;
}

const WindowManager::Client* windowOfStream(const std::vector<WindowManager::Client>& windows,
                                       const AudioStream& stream) {
    if (stream.pid > 1) {
        int pid = stream.pid;
        for (int step = 0; step < 4 && pid > 1; ++step, pid = parentOf(pid)) {
            for (const WindowManager::Client& window : windows)
                if (window.pid == pid) return &window;
        }
        // The stream may come from a program the window's process started.
        for (const WindowManager::Client& window : windows) {
            int up = window.pid;
            for (int step = 0; step < 6 && up > 1; ++step, up = parentOf(up))
                if (up == stream.pid) return &window;
        }
    }
    for (const std::string& raw : {stream.application, stream.binary}) {
        const std::string name = squashed(raw);
        if (name.size() < 4) continue;
        for (const WindowManager::Client& window : windows) {
            for (const std::string& other : {squashed(window.title), squashed(window.appId)}) {
                if (other.size() >= 4 && (other.find(name) != std::string::npos || name.find(other) != std::string::npos))
                    return &window;
            }
        }
    }
    return nullptr;
}

}  // namespace

const PowerState* Bar::updatePower() {
    powerView_ = app_.powerView();
    return powerView_.available || !powerView_.devices.empty() ? &powerView_ : nullptr;
}

void Bar::updateAppIcons(const AudioState& audio) {
    std::vector<AppKey> keys;
    for (const AudioStream& stream : audio.apps)
        keys.push_back({stream.index, stream.name, stream.icon, stream.binary, stream.application, stream.pid});
    const auto now = std::chrono::steady_clock::now();
    bool missing = false;
    for (const AppKey& key : keys) missing = missing || !appIconCache_.contains(key.index);
    if (keys == appKeys_ && (!missing || now - appIconsAt_ < std::chrono::seconds(3))) return;
    appKeys_ = keys;
    appIconsAt_ = now;
    appIconCache_.clear();
    if (audio.apps.empty()) return;

    const std::vector<WindowManager::Client> windows = app_.windowList();
    for (const AudioStream& stream : audio.apps) {
        std::shared_ptr<const Image> icon;
        // The window's own icon first: a game's audio says "games" or "java", its window says who it is.
        if (const WindowManager::Client* window = windowOfStream(windows, stream))
            icon = app_.appIcon(window->appId, window->pid);
        for (const std::string* name : {&stream.icon, &stream.binary, &stream.application}) {
            if (icon) break;
            if (!name->empty()) icon = app_.appIcon(*name, stream.pid);
        }
        if (icon) appIconCache_[stream.index] = std::move(icon);
    }
}

// Looks up the focused window's icon and measures its title, once per change.
void Bar::updateWindow() {
    const std::optional<WindowItem> window = app_.activeWindowOn(output_.name);
    if (window && window != shownWindow_) {
        windowIcon_ = app_.appIcon(window->appId, window->pid);
        const std::string& title = window->title.empty() ? window->appId : window->title;
        windowTitleWidth_ = app_.renderer().textWidth(title, windowTitleStyle()) + 2;
    }
    if (window) shownWindow_ = window;
    ui_.setWindow(window, windowIcon_, windowTitleWidth_);
}

void Bar::onGrabCleared(void* data, hyprland_focus_grab_v1* grab) {
    auto& bar = *static_cast<Bar*>(data);
    hyprland_focus_grab_v1_destroy(grab);
    bar.grab_ = nullptr;
    // The compositor means a click beyond this surface. It must not be taken at
    // its word when the pointer is on the popup itself or the grab has only just
    // begun: that is the compositor clearing it for its own reasons, and closing
    // would make popups vanish as they open.
    const bool onPopup = bar.pointer_ && !bar.outsidePopup();
    const bool fresh = std::chrono::steady_clock::now() - bar.grabStart_ < std::chrono::milliseconds(400);
    std::fprintf(stderr, "focus grab cleared (%s)\n",
                 onPopup ? "ignored: pointer on the popup" : fresh ? "ignored: just created" : "closing the popup");
    if (onPopup || fresh) return;
    bar.ui_.closePopup();
    bar.requestRedraw();
}

// An open popup takes the keyboard, for Escape, and asks Hyprland to tell us
// about clicks anywhere else. Neither is held while no popup is open, so the
// bar never gets in the way of typing.
void Bar::syncPopup() {
    const bool open = ui_.popupOpen();
    if (open == popupShown_) return;
    popupShown_ = open;
    // A popup and the control centre do not share the screen.
    if (open) {
        app_.closePanel();
        app_.hideSong();
    }

    // Exclusive, because the click that opened the popup came before the bar could
    // ask for focus, and "on demand" only gives it on a click. Escape closes the
    // popup, which hands the keyboard back.
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        layerSurface_, open ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE
                            : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    if (output_.catcher)
        output_.catcher->setActive(open, app_.atBottom(), theme::barMargin, width_, height_);
    static const bool noGrab = std::getenv("NEWSHELL_NO_FOCUS_GRAB") != nullptr;
    if (open && !grab_ && app_.focusGrabManager() && !noGrab) {
        grabStart_ = std::chrono::steady_clock::now();
        static const hyprland_focus_grab_v1_listener grabListener = {.cleared = onGrabCleared};
        grab_ = hyprland_focus_grab_manager_v1_create_grab(app_.focusGrabManager());
        hyprland_focus_grab_v1_add_listener(grab_, &grabListener, this);
        hyprland_focus_grab_v1_add_surface(grab_, surface_);
        hyprland_focus_grab_v1_commit(grab_);
    } else if (!open && grab_) {
        hyprland_focus_grab_v1_destroy(grab_);
        grab_ = nullptr;
    }
}

// Only the pills take pointer input; clicks in the gaps reach what is below.
void Bar::setInputRegion() {
    wl_region* region = wl_compositor_create_region(app_.compositor());
    // While a popup is open the whole surface listens, so a click beside the
    // popup can close it.
    if (ui_.popupOpen()) wl_region_add(region, 0, 0, width_, height_);
    for (const Rect& pill : scene_.pills) {
        wl_region_add(region, static_cast<int>(std::floor(pill.x)),
                      static_cast<int>(std::floor(pill.y)),
                      static_cast<int>(std::ceil(pill.width)),
                      static_cast<int>(std::ceil(pill.height)));
    }
    wl_surface_set_input_region(surface_, region);
    wl_region_destroy(region);
}

void Bar::setScale(std::uint32_t scale120) {
    if (scale120 == 0 || scale120 == scale120_) return;
    scale120_ = scale120;
    std::printf("%s: scale %.3f\n", output_.name.c_str(), scale120_ / 120.0);
    requestRedraw();
}

void Bar::onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                      std::uint32_t width, std::uint32_t height) {
    auto& bar = *static_cast<Bar*>(data);
    zwlr_layer_surface_v1_ack_configure(layerSurface, serial);
    const int newWidth = static_cast<int>(width);
    const int newHeight = height ? static_cast<int>(height) : theme::surfaceHeight;
    if (newWidth != bar.width_ || newHeight != bar.height_) {
        bar.width_ = newWidth;
        bar.height_ = newHeight;
        std::printf("%s: bar is %dx%d logical pixels\n", bar.output_.name.c_str(), newWidth,
                    newHeight);
    }
    // A configure must be answered right away, even if a frame is pending.
    bar.wholeFrame_ = true;
    bar.draw();
}

void Bar::onClosed(void* data, zwlr_layer_surface_v1*) {
    auto& bar = *static_cast<Bar*>(data);
    bar.output_.bar.reset();  // deletes this Bar: touch nothing afterwards
}

void Bar::onPreferredBufferScale(void* data, wl_surface*, std::int32_t factor) {
    auto& bar = *static_cast<Bar*>(data);
    // Integer fallback, only used when fractional scaling is unavailable.
    if (!bar.fractionalScale_) bar.setScale(static_cast<std::uint32_t>(std::max(factor, 1)) * 120);
}

void Bar::onFractionalScale(void* data, wp_fractional_scale_v1*, std::uint32_t scale120) {
    static_cast<Bar*>(data)->setScale(scale120);
}

void Bar::onFrame(void* data, wl_callback* callback, std::uint32_t) {
    auto& bar = *static_cast<Bar*>(data);
    wl_callback_destroy(callback);
    bar.frame_ = nullptr;
    // Nothing changed means nothing is drawn: an idle bar costs no CPU.
    if (bar.dirty_) bar.draw();
}
