#include "switcher.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <random>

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
    : ShellWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-wallpapers"), outputName_(std::move(outputName)),
      monitors_(std::move(monitors)) {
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

    // As wide as the monitor, with the panel in the middle. The height is for a typical width and put right
    // when the width is known.
    width_ = 1280;
    place(edgeLeft | edgeRight | edgeBottom, 0, 460);
    zwlr_layer_surface_v1_set_margin(layer_, 0, 0, app_.atBottom() ? barClearance : 0, 0);
    takeKeyboard(true);
    slide_.setTarget(1.0f);
    map();
}

void Switcher::close() {
    if (!open_) return;
    open_ = false;
    slide_.setTarget(0.0f);
    endGrab();
    takeKeyboard(false);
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
        if (outsidePanels()) {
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

void Switcher::advance(float seconds) {
    slide_.step(seconds);
    position_.step(seconds);
}

SwitcherState Switcher::gather() {
    Wallpapers& wallpapers = app_.wallpapers();
    const auto& files = wallpapers.files();
    SwitcherState state;
    state.scale = scale();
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

void Switcher::resized(int width, int height) {
    // Room for the panel and its margins, and for the slide.
    const float panel = switcherPanelHeight(static_cast<float>(width ? width : width_));
    const int wanted = static_cast<int>(panel + 2 * switcherMargin);
    if (height != wanted) {
        zwlr_layer_surface_v1_set_size(layer_, 0, static_cast<std::uint32_t>(wanted));
        wl_surface_commit(surface_);
    }
    configured(width, wanted);
}

Scene Switcher::layout(Renderer&) { return layoutSwitcher(static_cast<float>(width_), static_cast<float>(height_), gather(), ui_); }

void Switcher::laidOut() {
    // Only the panel takes clicks, and not once it is on its way out.
    setInput(open_ ? scene_.popupPanels : std::vector<Rect>{});
    if (open_ && !grabTried_) {
        grabTried_ = true;
        grabFocus();
    }
}

void Switcher::clickedElsewhere() {
    if (open_) close();
}

void Switcher::closed() {
    // The compositor took the surface away: there is nothing left to take leave with.
    open_ = false;
    slide_.jump(0.0f);
    slide_.setTarget(0.0f);
    drawn_ = true;
}

