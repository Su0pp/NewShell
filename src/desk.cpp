#include "desk.hpp"

#include <algorithm>
#include <cmath>

#include <wayland-egl.h>

#include "app.hpp"
#include "menu.hpp"

using namespace std::chrono_literals;

namespace {

constexpr float border = 12, iconTop = 8, lineHeight = 17;

// The icons, and with them the cells of the grid, follow the setting.
float iconSize() { return static_cast<float>(Settings::get().desktopIconSize()); }
float cellWidth() { return std::max(92.0f, iconSize() + 48); }
float cellHeight() { return iconSize() + 56; }
float nameTop() { return iconSize() + 14; }

theme::Color faded(theme::Color color, float opacity) {
    color.a *= opacity;
    return color;
}

TextStyle nameStyle(theme::Color color, int lines) {
    TextStyle style{theme::fontText, 13, theme::weightText, color};
    style.maxLines = lines;
    style.centred = true;
    return style;
}

// How much of a name stands before its ending ("photo" of "photo.png").
std::size_t stemOf(const std::string& name, bool folder) {
    const std::size_t dot = name.rfind('.');
    return folder || dot == std::string::npos || dot == 0 ? name.size() : dot;
}

std::size_t back(const std::string& text, std::size_t at) {
    if (at > 0) --at;
    while (at > 0 && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) --at;
    return at;
}
std::size_t forward(const std::string& text, std::size_t at) {
    if (at < text.size()) ++at;
    while (at < text.size() && (static_cast<unsigned char>(text[at]) & 0xC0) == 0x80) ++at;
    return at;
}

}  // namespace

// The picture that follows the pointer while files are dragged. It is drawn once.
struct Desk::DragPicture {
    const int size = static_cast<int>(iconSize()) + 16;

    DragPicture(App& app, std::shared_ptr<const Image> image, std::size_t count, std::uint32_t scale120) : app(app) {
        surface = wl_compositor_create_surface(app.compositor());
        const int scale = std::max(1, static_cast<int>((scale120 + 119) / 120));
        if (app.viewporter()) {
            viewport = wp_viewporter_get_viewport(app.viewporter(), surface);
            wp_viewport_set_destination(viewport, size, size);
        } else {
            wl_surface_set_buffer_scale(surface, scale);
        }
        window = wl_egl_window_create(surface, size * scale, size * scale);
        egl = app.egl().createSurface(window);
        app.egl().makeCurrent(egl);
        Renderer& renderer = app.renderer();
        renderer.begin(size, size, size * scale, size * scale);
        const Rect box{8, 8, iconSize(), iconSize()};
        if (image) renderer.picture(fitted(box, *image), 6, *image, 0.85f);
        else renderer.roundedRect(box, 14, faded(theme::primaryContainer, 0.9f));
        if (count > 1) {
            const Rect badge{iconSize() - 10, iconSize() - 8, 24, 22};
            renderer.roundedRect(badge, 11, theme::primary);
            renderer.text(badge, std::to_string(count), {theme::fontText, theme::textSm, theme::weightBold, theme::onPrimary});
        }
    }
    // Once the drag has begun: only then the surface is a drag's picture.
    void show() const { app.egl().swap(egl, {}); }
    ~DragPicture() {
        app.egl().destroySurface(egl);
        wl_egl_window_destroy(window);
        if (viewport) wp_viewport_destroy(viewport);
        wl_surface_destroy(surface);
    }
    App& app;
    wl_surface* surface = nullptr;
    wp_viewport* viewport = nullptr;
    wl_egl_window* window = nullptr;
    EGLSurface egl = EGL_NO_SURFACE;
};

Desk::Desk(App& app, wl_output* output, std::string outputName)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_BOTTOM, "newshell-desktop"), outputName_(std::move(outputName)) {
    zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    keyboard(false);
    map();
}

Desk::~Desk() = default;

KeyHold::KeyHold(App& app, wl_output* output, std::string outputName)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-typing"), outputName_(std::move(outputName)) {
    zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    map();
}

void KeyHold::pointerButton(bool pressed) {
    if (!pressed) return;
    if (Desk* desk = app_.deskOn(outputName_)) desk->endRename(true);
}

// ---- The keyboard ---------------------------------------------------------------------

// Hyprland gives a surface that may have the keyboard the keyboard as soon as the pointer is over it, so that
// moving the mouse off a window would take the typing away. There it may have it only after a click.
void Desk::keyboard(bool here) {
    if (here) return;
    const bool eager = app_.wm() && std::string_view(app_.wm()->name()) == "Hyprland";
    const int wanted = eager ? ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE : ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND;
    if (wanted == keyboardWanted_) return;
    keyboardWanted_ = wanted;
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, static_cast<std::uint32_t>(wanted));
    if (width_ > 0) wl_surface_commit(surface_);
}

void Desk::wantKeyboard() {
    const int wanted = ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_ON_DEMAND;
    if (wanted == keyboardWanted_) return;
    keyboardWanted_ = wanted;
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, static_cast<std::uint32_t>(wanted));
    wl_surface_commit(surface_);
}

void Desk::escape() {
    DeskState& state = app_.desk();
    if (!state.renaming.empty()) {
        endRename(false);
        return;
    }
    state.chosen.clear();
    keyboard(false);
    app_.deskChanged();
}

void Desk::startRename(const std::string& name) {
    const DeskFile* file = app_.deskFolder().find(name);
    if (!file) return;
    DeskState& state = app_.desk();
    state.chosen = {name};
    state.last = name;
    state.renaming = name;
    state.typed = name;
    state.caret = stemOf(name, file->folder);
    state.all = true;
    app_.deskChanged();
}

void Desk::endRename(bool keep) {
    DeskState& state = app_.desk();
    if (state.renaming.empty()) return;
    const std::string from = std::exchange(state.renaming, {});
    if (keep && !state.typed.empty() && state.typed != from) {
        const std::string wrong = app_.deskFolder().rename(from, state.typed);
        if (wrong.empty()) {
            state.chosen = {state.typed};
            state.last = state.typed;
        } else {
            problem(wrong);
        }
    }
    wantKeyboard();
    app_.deskChanged();
}

void Desk::typed(const KeyPress& press) {
    using Kind = KeyPress::Kind;
    DeskState& state = app_.desk();
    if (!state.renaming.empty()) {
        std::string& text = state.typed;
        std::size_t& caret = state.caret;
        const auto cutMarked = [&] {
            if (!state.all) return false;
            text.erase(0, caret);
            caret = 0;
            return true;
        };
        switch (press.kind) {
            case Kind::Enter: endRename(true); return;
            case Kind::Text:
            case Kind::Paste: {
                std::string added = press.kind == Kind::Text ? press.text : app_.input() ? app_.input()->clipboardText() : "";
                std::erase_if(added, [](char c) { return c == '/' || static_cast<unsigned char>(c) < 0x20; });
                cutMarked();
                if (text.size() + added.size() <= 255) {
                    text.insert(caret, added);
                    caret += added.size();
                }
                break;
            }
            case Kind::Backspace:
                if (!cutMarked()) {
                    const std::size_t from = back(text, caret);
                    text.erase(from, caret - from);
                    caret = from;
                }
                break;
            case Kind::Delete:
                if (!cutMarked()) text.erase(caret, forward(text, caret) - caret);
                break;
            case Kind::Left: caret = state.all ? 0 : back(text, caret); break;
            case Kind::Right: caret = state.all ? caret : forward(text, caret); break;
            case Kind::Home: caret = 0; break;
            case Kind::End: caret = text.size(); break;
            case Kind::SelectAll:
                caret = text.size();
                state.all = true;
                app_.deskChanged();
                return;
            default: return;
        }
        state.all = false;
        app_.deskChanged();
        return;
    }
    DeskFolder& folder = app_.deskFolder();
    switch (press.kind) {
        case Kind::Enter: openChosen(); return;
        case Kind::Delete: trashChosen(); return;
        case Kind::Rename:
            if (state.chosen.size() == 1) startRename(*state.chosen.begin());
            return;
        case Kind::Copy: copyChosen(false); return;
        case Kind::Paste:
            if (app_.input()) folder.take(app_.input()->clipboardFiles(), false, "", std::nullopt);
            return;
        case Kind::SelectAll:
            for (const DeskFile& file : folder.files())
                if (!file.monitor.empty()) state.chosen.insert(file.name);
            app_.deskChanged();
            return;
        case Kind::Menu:
            if (const DeskFile* file = folder.find(state.last); file && state.chosen.contains(state.last) && file->monitor == outputName_) {
                const Rect cell = cellAt(file->column, file->row);
                menuFor(state.last, cell.x + cell.width / 2, cell.y + iconTop + iconSize());
            }
            return;
        case Kind::Left:
        case Kind::Right:
        case Kind::Up:
        case Kind::Down: break;
        default: return;
    }
    // The nearest one in that direction.
    const DeskFile* from = folder.find(state.last);
    if (!from || from->monitor != outputName_) from = nullptr;
    const DeskFile* best = nullptr;
    float bestFar = 0;
    for (const DeskFile& file : folder.files()) {
        if (file.monitor != outputName_ || &file == from) continue;
        float far;
        if (from) {
            const auto dx = static_cast<float>(file.column - from->column), dy = static_cast<float>(file.row - from->row);
            const bool sideways = press.kind == Kind::Left || press.kind == Kind::Right;
            const float along = press.kind == Kind::Left ? -dx : press.kind == Kind::Right ? dx : press.kind == Kind::Up ? -dy : dy;
            if (along <= 0) continue;
            far = along + 3 * std::abs(sideways ? dy : dx);
        } else {
            far = static_cast<float>(file.column * 1000 + file.row);
        }
        if (!best || far < bestFar) {
            best = &file;
            bestFar = far;
        }
    }
    if (best) choose(best->name, press.shift);
}

// ---- What is chosen -------------------------------------------------------------------

void Desk::choose(const std::string& name, bool more) {
    DeskState& state = app_.desk();
    if (!more) state.chosen.clear();
    state.chosen.insert(name);
    state.last = name;
    app_.deskChanged();
}

void Desk::problem(const std::string& text) {
    app_.say("\U000F0028", "Desktop", text);
}

void Desk::open(const std::string& name) {
    DeskFolder& folder = app_.deskFolder();
    const DeskFile* file = folder.find(name);
    if (!file) return;
    if (file->untrusted) {
        // It says it starts a program, but nobody marked it as one yet.
        const Rect cell = cellAt(file->column, file->row);
        menuFor(name, cell.x + cell.width / 2, cell.y + iconTop + iconSize());
        return;
    }
    if (file->folder) App::openFolder(file->path);
    else folder.open(*file);
}

void Desk::openChosen() {
    const std::set<std::string> chosen = app_.desk().chosen;
    if (chosen.size() > 20) return;  // surely not meant
    for (const std::string& name : chosen) open(name);
}

void Desk::trashChosen() {
    DeskState& state = app_.desk();
    if (state.chosen.empty()) return;
    const std::string wrong = app_.deskFolder().trash({state.chosen.begin(), state.chosen.end()});
    if (!wrong.empty()) problem(wrong);
    state.chosen.clear();
    app_.deskChanged();
}

void Desk::copyChosen(bool asText) {
    std::vector<std::string> command =
        asText ? std::vector<std::string>{"sh", "-c", "printf '%s' \"$1\" | wl-copy", "sh"}
               : std::vector<std::string>{"sh", "-c", "printf '%s\\r\\n' \"$@\" | wl-copy --type text/uri-list", "sh"};
    std::string lines;
    for (const std::string& name : app_.desk().chosen) {
        const DeskFile* file = app_.deskFolder().find(name);
        if (!file) continue;
        if (asText) lines += (lines.empty() ? "" : "\n") + file->path;
        else command.push_back(fileUri(file->path));
    }
    if (asText) command.push_back(lines);
    if (command.size() > 4) launchCommand(command);
}

void Desk::sendChosen(const std::string& device) {
    std::vector<std::string> paths;
    for (const std::string& name : app_.desk().chosen)
        if (const DeskFile* file = app_.deskFolder().find(name); file && !file->folder) paths.push_back(file->path);
    if (paths.empty()) problem("Folders cannot be sent, only files");
    else if (Phone* phone = app_.phone()) phone->sendPaths(device, paths);
}

// ---- The menus ------------------------------------------------------------------------

void Desk::menuFor(const std::string& name, float x, float y) {
    const DeskFile* file = app_.deskFolder().find(name);
    if (!file) return;
    DeskState& state = app_.desk();
    if (!state.chosen.contains(name)) choose(name, false);
    const bool several = state.chosen.size() > 1;
    App& app = app_;
    const std::string monitor = outputName_;
    // The monitor may be gone by the time something is picked.
    const auto on = [&app, monitor](auto act) {
        return [&app, monitor, act] {
            if (Desk* desk = app.deskOn(monitor)) act(*desk);
        };
    };
    std::vector<MenuEntry> entries;
    if (file->untrusted && !several)
        entries.push_back({"Allow launching", "\U000F0565", [&app, name] { app.deskFolder().trust(name); }});
    else
        entries.push_back({"Open", "\U000F03CC", on([](Desk& desk) { desk.openChosen(); })});
    if (!several) entries.push_back({"Rename", "\U000F0CB6", on([name](Desk& desk) { desk.startRename(name); })});
    entries.push_back({"Copy", "\U000F018F", on([](Desk& desk) { desk.copyChosen(false); }), false, true});
    entries.push_back({several ? "Copy paths" : "Copy path", "\U000F0214", on([](Desk& desk) { desk.copyChosen(true); })});
    if (const Phone* phone = app_.phone())
        for (const PhoneDevice& device : phone->state().devices)
            if (device.connected() && device.takesFiles)
                entries.push_back({"Send to " + device.name, "\U000F0552", on([id = device.id](Desk& desk) { desk.sendChosen(id); })});
    entries.push_back({"Move to trash", "\U000F01B4", on([](Desk& desk) { desk.trashChosen(); }), true, true});
    app_.openMenu(outputName_, x, y + app_.workTop(), false, std::move(entries));
}

void Desk::menuForGround(float x, float y) {
    App& app = app_;
    const std::string monitor = outputName_;
    const auto [column, row] = cellOf(x, y);
    std::vector<MenuEntry> entries;
    entries.push_back({"New folder", "\U000F0257", [&app, monitor, column, row] {
                           const std::string name = app.deskFolder().makeFolder();
                           if (name.empty()) return;
                           app.deskFolder().place({{name, monitor, column, row}});
                           app.desk().renameSoon = name;
                       }});
    if (app_.input() && app_.input()->clipboardHasFiles())
        entries.push_back({"Paste", "\U000F0192", [&app, monitor, column, row] {
                               if (app.input())
                                   app.deskFolder().take(app.input()->clipboardFiles(), false, "", DeskFolder::Place{"", monitor, column, row});
                           }, false, false, true});
    entries.push_back({"Open in file manager", "\U000F0770", [&app] { App::openFolder(app.deskFolder().path()); }});
    entries.push_back({"Sort by name", "\U000F05BD", [&app] { app.deskFolder().sort(DeskFolder::Order::Name); app.deskChanged(); }, false, true});
    entries.push_back({"Sort by type", "\U000F04BA", [&app] { app.deskFolder().sort(DeskFolder::Order::Type); app.deskChanged(); }});
    entries.push_back({"Change wallpaper", "\U000F02E9", [&app, monitor] { app.openSwitcher(monitor); }, false, true});
    entries.push_back({"Shell settings", "\U000F0493", [&app] { app.openSettings(); }});
    app_.openMenu(outputName_, x, y + app_.workTop(), false, std::move(entries));
}

// ---- The pointer ----------------------------------------------------------------------

void Desk::pointerButton(bool pressed) {
    if (!pointer_) return;
    const auto [x, y] = *pointer_;
    DeskState& state = app_.desk();
    const Control over = scene_.controlAt(x, y);
    const bool more = app_.input() && (app_.input()->ctrlHeld() || app_.input()->shiftHeld());
    if (pressed) {
        app_.deskPressed();
        if (!state.renaming.empty()) {
            if (over.kind == ControlKind::DeskItem && over.id == state.renaming) return;
            endRename(true);
        }
        wantKeyboard();
        narrow_ = false;
        if (over.kind == ControlKind::DeskItem) {
            pressed_ = over.id;
            pressX_ = x;
            pressY_ = y;
            if (more) {
                if (state.chosen.contains(over.id)) {
                    state.chosen.erase(over.id);
                    app_.deskChanged();
                } else {
                    choose(over.id, true);
                }
            } else if (state.chosen.contains(over.id)) {
                narrow_ = true;  // several may be dragged from here
            } else {
                choose(over.id, false);
            }
        } else {
            clicked_.clear();
            bandKept_ = more ? state.chosen : std::set<std::string>{};
            state.chosen = bandKept_;
            band_ = {x, y};
            app_.deskChanged();
        }
        return;
    }
    if (band_) {
        band_.reset();
        if (state.chosen.empty()) keyboard(false);
        requestRedraw();
        return;
    }
    const std::string name = std::exchange(pressed_, {});
    if (name.empty()) return;
    if (narrow_) choose(name, false);
    const auto now = Clock::now();
    if (!more && clicked_ == name && now - clickedAt_ < 450ms) {
        clicked_.clear();
        open(name);
    } else {
        clicked_ = name;
        clickedAt_ = now;
    }
}

void Desk::pointerSecondary() {
    if (!pointer_ || band_ || !pressed_.empty()) return;
    const auto [x, y] = *pointer_;
    app_.deskPressed();
    if (!app_.desk().renaming.empty()) endRename(true);
    const Control over = scene_.controlAt(x, y);
    if (over.kind == ControlKind::DeskItem) {
        menuFor(over.id, x, y);
    } else {
        app_.desk().chosen.clear();
        app_.deskChanged();
        menuForGround(x, y);
    }
}

bool Desk::pointerMoved(float x, float y) {
    const bool other = LayerWindow::pointerMoved(x, y);
    if (band_) {
        const Rect band{std::min(x, band_->first), std::min(y, band_->second), std::abs(x - band_->first), std::abs(y - band_->second)};
        std::set<std::string> chosen = bandKept_;
        for (const DeskFile& file : app_.deskFolder().files()) {
            if (file.monitor != outputName_) continue;
            const Rect cell = cellAt(file.column, file.row);
            if (cell.x + 16 < band.x + band.width && cell.x + cell.width - 16 > band.x && cell.y + 8 < band.y + band.height &&
                cell.y + cell.height - 16 > band.y)
                chosen.insert(file.name);
        }
        app_.desk().chosen = std::move(chosen);
        requestRedraw();
    } else if (!pressed_.empty() && std::hypot(x - pressX_, y - pressY_) > 7) {
        beginDrag();
    }
    return other;
}

void Desk::pointerLeft() {
    LayerWindow::pointerLeft();
    band_.reset();
    pressed_.clear();
    requestRedraw();
}

void Desk::beginDrag() {
    const std::string held = std::exchange(pressed_, {});
    clicked_.clear();
    DeskFolder& folder = app_.deskFolder();
    const DeskFile* first = folder.find(held);
    if (!first || !app_.input()) return;
    DeskState& state = app_.desk();
    if (!state.chosen.contains(held)) state.chosen.insert(held);
    state.last = held;  // the one under the pointer: the others keep their distance to it
    std::vector<std::string> paths;
    for (const std::string& name : state.chosen)
        if (const DeskFile* file = folder.find(name)) paths.push_back(file->path);
    dragPicture_ = std::make_unique<DragPicture>(app_, first->thumbnail ? first->thumbnail : first->icon, paths.size(), scale120_);
    App& app = app_;
    const std::string monitor = outputName_;
    const bool begun = app_.input()->startDrag(surface_, dragPicture_->surface, paths, [&app, monitor] {
        app.desk().dragged.clear();
        if (Desk* desk = app.deskOn(monitor)) desk->dragPicture_.reset();
        app.deskChanged();
    });
    if (!begun) {
        dragPicture_.reset();
        return;
    }
    dragPicture_->show();
    state.dragged = state.chosen;
    app_.deskChanged();
}

bool Desk::dragOver(float x, float y, bool internal) {
    const Control over = scene_.controlAt(x, y);
    const DeskFile* file = over.kind == ControlKind::DeskItem ? app_.deskFolder().find(over.id) : nullptr;
    const std::string into = file && file->folder && !(internal && app_.desk().dragged.contains(file->name)) ? file->name : "";
    if (into != dropInto_ || !dropHere_) {
        dropInto_ = into;
        dropHere_ = true;
        requestRedraw();
    }
    return true;
}

void Desk::dragLeft() {
    dropHere_ = false;
    dropInto_.clear();
    requestRedraw();
}

void Desk::dropped(float x, float y, const std::vector<std::string>& paths, bool internal, bool move) {
    DeskFolder& folder = app_.deskFolder();
    DeskState& state = app_.desk();
    const Control over = scene_.controlAt(x, y);
    const DeskFile* file = over.kind == ControlKind::DeskItem ? folder.find(over.id) : nullptr;
    const auto [column, row] = cellOf(x, y);
    if (file && file->folder && !(internal && state.dragged.contains(file->name))) {
        folder.take(paths, move, file->name, std::nullopt);
        if (internal) state.chosen.clear();
    } else if (!internal) {
        folder.take(paths, move, "", DeskFolder::Place{"", outputName_, column, row});
    } else if (const DeskFile* held = folder.find(state.last)) {
        std::vector<DeskFolder::Place> places{{held->name, outputName_, column, row}};
        for (const std::string& name : state.dragged) {
            const DeskFile* other = folder.find(name);
            if (!other || other == held) continue;
            const bool together = other->monitor == held->monitor;
            places.push_back({name, outputName_, column + (together ? other->column - held->column : 0),
                              row + (together ? other->row - held->row : 0)});
        }
        folder.place(places);
    }
    app_.deskChanged();
}

// ---- Drawing --------------------------------------------------------------------------

void Desk::setInset(float top, float bottom) {
    if (top == insetTop_ && bottom == insetBottom_) return;
    insetTop_ = top;
    insetBottom_ = bottom;
    app_.deskChanged();
}

std::optional<DeskFolder::Grid> Desk::grid() const {
    if (width_ <= 0 || height_ <= 0) return std::nullopt;
    const float w = static_cast<float>(width_) - 2 * border, h = static_cast<float>(height_) - 2 * border - insetTop_ - insetBottom_;
    return DeskFolder::Grid{outputName_, std::max(1, static_cast<int>(w / cellWidth())), std::max(1, static_cast<int>(h / cellHeight()))};
}

Rect Desk::cellAt(int column, int row) const {
    return {border + static_cast<float>(column) * cellWidth(), border + insetTop_ + static_cast<float>(row) * cellHeight(), cellWidth(), cellHeight()};
}

std::pair<int, int> Desk::cellOf(float x, float y) const {
    const auto grid = this->grid().value_or(DeskFolder::Grid{outputName_, 1, 1});
    return {std::clamp(static_cast<int>(std::floor((x - border) / cellWidth())), 0, grid.columns - 1),
            std::clamp(static_cast<int>(std::floor((y - border - insetTop_) / cellHeight())), 0, grid.rows - 1)};
}

bool Desk::blank() const {
    if (band_ || dropHere_) return false;
    return std::ranges::none_of(app_.deskFolder().files(), [&](const DeskFile& file) { return file.monitor == outputName_; });
}

Scene Desk::layout(Renderer& renderer) {
    Scene scene;
    // Another size: other cells.
    if (const auto now = grid(); now != laidOut_) {
        laidOut_ = now;
        app_.deskChanged();
    }
    const DeskState& state = app_.desk();
    for (DeskFile& file : app_.deskFolder().files()) {
        if (file.monitor != outputName_) continue;
        const Rect cell = cellAt(file.column, file.row);
        const Control control{ControlKind::DeskItem, file.name};
        const bool chosen = state.chosen.contains(file.name), held = state.dragged.contains(file.name);
        const bool target = !dropInto_.empty() && dropInto_ == file.name;
        const float alpha = held ? 0.4f : 1.0f;

        if (!file.iconTried) {
            file.iconTried = true;
            file.icon = nullptr;
            // Tried again when a picture arrives, while a game's own is on its way.
            if (file.app) file.icon = app_.entryIcon(*file.app, file.iconTried);
            for (const std::string& name : file.iconNames)
                if (file.icon || (file.icon = app_.bigIcon(name))) break;
        }
        if (file.picture) {
            const std::string url = (iconSize() > 64 ? "bigicon:" : "icon:") + fileUri(file.path) + "#" + std::to_string(file.stamp);
            if (std::shared_ptr<const Image> small = app_.art().get(url)) {
                file.thumbnail = std::move(small);
                file.picture = false;  // it is kept here from now on
            }
        }

        const float over = ui_.hoverAmount(control);
        const Rect back{cell.x + 3, cell.y + 1, cell.width - 6, cell.height - 4};
        if (target) scene.shapes.push_back({back, 16, faded(theme::primary, 0.45f)});
        else if (chosen) scene.shapes.push_back({back, 16, faded(theme::primaryContainer, 0.72f + 0.08f * over)});
        else if (over > 0.01f) scene.shapes.push_back({back, 16, faded(theme::surface, 0.32f * over)});

        const Rect icon{cell.x + (cell.width - iconSize()) / 2, cell.y + iconTop, iconSize(), iconSize()};
        if (file.thumbnail) {
            const Rect picture = fitted(icon, *file.thumbnail);
            scene.shapes.push_back({{picture.x - 1.5f, picture.y - 1.5f, picture.width + 3, picture.height + 3}, 7, faded({1, 1, 1, 1}, 0.85f * alpha)});
            scene.pictures.push_back({picture, 6, file.thumbnail, alpha});
        } else if (file.icon) {
            scene.pictures.push_back({icon, 0, file.icon, alpha});
        } else {
            scene.shapes.push_back({{icon.x + 6, icon.y + 4, iconSize() - 12, iconSize() - 8}, 12, faded(theme::surfaceContainerHighest, alpha)});
            scene.labels.push_back({icon, file.folder ? "\U000F024B" : file.app || file.untrusted ? "\U000F08C6" : "\U000F0214",
                                    {theme::fontIcon, iconSize() * 0.46f, 400, theme::primary, true}, alpha});
        }

        if (state.renaming == file.name) {
            const TextStyle style{theme::fontText, 13, theme::weightText, theme::onSurface};
            const float all = renderer.textWidth(state.typed, style), upTo = renderer.textWidth(state.typed.substr(0, state.caret), style);
            const float width = std::clamp(all + 22, cell.width - 6, 260.0f), room = width - 18;
            const float x = std::clamp(cell.x + (cell.width - width) / 2, 4.0f, static_cast<float>(width_) - width - 4);
            const Rect field{x, cell.y + nameTop() - 2, width, 26};
            // Text longer than the field is moved so that the caret shows.
            const float shift = all <= room ? (room - all) / 2 : -std::max(0.0f, upTo - room);
            const float left = field.x + 9 + shift;
            scene.top.shapes.push_back({{field.x - 2, field.y - 2, field.width + 4, field.height + 4}, 10, theme::primary});
            scene.top.shapes.push_back({field, 8, theme::surfaceContainerHigh});
            if (state.all) {
                const float from = std::max(left, field.x + 6), to = std::min(left + upTo, field.x + field.width - 6);
                scene.top.shapes.push_back({{from - 1, field.y + 4, to - from + 2, field.height - 8}, 4, faded(theme::primary, 0.45f)});
            } else {
                scene.top.shapes.push_back({{left + upTo, field.y + 5, 1.5f, field.height - 10}, 0, theme::primary});
            }
            // Only what fits: from the first letter in view.
            std::size_t start = 0;
            float hidden = 0;
            while (left + hidden < field.x + 4 && start < state.typed.size()) {
                start = forward(state.typed, start);
                hidden = renderer.textWidth(state.typed.substr(0, start), style);
            }
            scene.top.labels.push_back({{left + hidden, field.y, field.x + field.width - 5 - left - hidden, field.height}, state.typed.substr(start), style, 1, true});
        } else {
            // The name keeps a dark edge, so that it reads on any wallpaper.
            const int lines = std::clamp(renderer.textLines(file.label, nameStyle(theme::onSurface, 1), cell.width - 12), 1, 2);
            const Rect box{cell.x + 6, cell.y + nameTop(), cell.width - 12, static_cast<float>(lines) * lineHeight};
            if (!chosen && !target) {
                const TextStyle shade = nameStyle(theme::hex(0x05060a), lines);
                for (const auto& [dx, dy] : {std::pair{0.0f, 1.0f}, {1.0f, 0.0f}, {-1.0f, 0.0f}, {0.0f, -1.0f}, {0.0f, 2.0f}})
                    scene.labels.push_back({{box.x + dx, box.y + dy, box.width, box.height}, file.label, shade, 0.55f * alpha});
            }
            scene.labels.push_back({box, file.label, nameStyle(chosen ? theme::onPrimaryContainer : theme::hex(0xf2f4ff), lines), alpha});
        }
        scene.hits.push_back({back, control});
    }
    if (band_ && pointer_) {
        const auto [x, y] = *pointer_;
        const Rect band{std::min(x, band_->first), std::min(y, band_->second), std::abs(x - band_->first), std::abs(y - band_->second)};
        if (band.width > 2 || band.height > 2) {
            const theme::Color line = faded(theme::primary, 0.9f);
            scene.top.shapes.push_back({band, 0, faded(theme::primary, 0.16f)});
            scene.top.shapes.push_back({{band.x, band.y, band.width, 1}, 0, line});
            scene.top.shapes.push_back({{band.x, band.y + band.height - 1, band.width, 1}, 0, line});
            scene.top.shapes.push_back({{band.x, band.y, 1, band.height}, 0, line});
            scene.top.shapes.push_back({{band.x + band.width - 1, band.y, 1, band.height}, 0, line});
        }
    }
    if (dropHere_ && dropInto_.empty())
        scene.shapes.insert(scene.shapes.begin(), {{4, 4 + insetTop_, static_cast<float>(width_) - 8, static_cast<float>(height_) - 8 - insetTop_ - insetBottom_}, 20, faded(theme::primary, 0.08f)});
    return scene;
}
