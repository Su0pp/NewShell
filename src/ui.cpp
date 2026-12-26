#include "ui.hpp"

#include <algorithm>
#include <charconv>

namespace {

constexpr int furthestMonth = 1200;  // a century each way

}  // namespace

void Interaction::hover(const Control& control) {
    hovered_ = control;
    updateTargets();
}

void Interaction::press() {
    pressed_ = hovered_;
    updateTargets();
}

Control Interaction::release() {
    const Control released = pressed_;
    pressed_ = {};
    Control clicked;
    // A click anywhere but on the device list or its button closes the list.
    const bool dragging =
        released.kind == ControlKind::Seek || released.kind == ControlKind::Level;
    if (released.kind != ControlKind::None && (dragging || released == hovered_) &&
        released.kind != ControlKind::DeviceMenu && released.kind != ControlKind::DeviceList) {
        devicesOpen_ = false;
    }
    if (dragging) {
        clicked = released;  // a drag may end anywhere
    } else if (released == hovered_ && isClickable(released)) {
        clicked = released;
        // A very quick click would otherwise end before its press is visible.
        buttons_[released].press.kick(8.0f);
        if (released.kind == ControlKind::Clock) toggle(Popup::Clock);
        if (released.kind == ControlKind::MonthPrevious) showMonth(monthOffset_ - 1);
        if (released.kind == ControlKind::MonthNext) showMonth(monthOffset_ + 1);
        if (released.kind == ControlKind::MonthToday) showMonth(0);
        if (released.kind == ControlKind::WeatherOpen) {
            forecastOpen_ = !forecastOpen_;
            agendaOpen_ = false;
            forecastDay_ = -1;
        }
        if (released.kind == ControlKind::WeatherDay) {
            int day = 0;
            std::from_chars(released.id.data(), released.id.data() + released.id.size(), day);
            forecastDay_ = day;
            daySlide_.jump(1.0f);
        }
        if (released.kind == ControlKind::CalendarDay) {
            agendaDay_ = std::atoll(released.id.c_str());
            agendaOpen_ = true;
            agendaScroll_ = 0;
        }
        if (released.kind == ControlKind::AgendaBack) agendaOpen_ = false;
        // The first click asks, anything else takes the question back.
        const bool asks = released.kind == ControlKind::AgendaRemove && agendaAsked_ != released.id;
        agendaAsked_ = asks ? released.id : "";
        if (asks) clicked = {};
        if (released.kind == ControlKind::WeatherBack) {
            if (forecastDay_ >= 0) {
                forecastDay_ = -1;
                daySlide_.jump(-1.0f);
            } else {
                forecastOpen_ = false;
            }
        }
        if (released.kind == ControlKind::Cover || released.kind == ControlKind::Title)
            toggle(Popup::Media);
        if (released.kind == ControlKind::Volume) toggle(Popup::Audio);
        if (released.kind == ControlKind::Battery) toggle(Popup::Power);
        if (released.kind == ControlKind::DeviceMenu)
            toggleDevices(released.id == "in" ? Devices::Input : Devices::Output);
        if (released.kind == ControlKind::TraySubmenu) {
            int entry = 0;
            std::from_chars(released.id.data(), released.id.data() + released.id.size(), entry);
            menuPath_.push_back(entry);
            menuScroll_ = 0;
            menuSlide_.jump(1.0f);
        }
        if (released.kind == ControlKind::TrayBack && !menuPath_.empty()) {
            menuPath_.pop_back();
            menuScroll_ = 0;
            menuSlide_.jump(-1.0f);
        }
    }
    updateTargets();
    return clicked;
}

void Interaction::leave() {
    hovered_ = {};
    pressed_ = {};
    updateTargets();
}

bool Interaction::scroll(int steps) {
    const ControlKind over = hovered_.kind;
    const bool overCalendar =
        over == ControlKind::Calendar || over == ControlKind::CalendarDay || over == ControlKind::MonthPrevious ||
        over == ControlKind::MonthNext || over == ControlKind::MonthToday;
    if (popup_ != Popup::Clock || !overCalendar) return false;
    const int before = monthOffset_;
    showMonth(monthOffset_ + steps);
    return monthOffset_ != before;
}

void Interaction::toggle(Popup popup) {
    popup_ = popup_ == popup ? Popup::None : popup;
    // The calendar always opens on the current month.
    if (popup_ == Popup::Clock) {
        monthOffset_ = 0;
        monthSlide_.jump(0.0f);
        // And on the month, not the forecast.
        forecastOpen_ = false;
        forecastDay_ = -1;
        forecast_.jump(0.0f);
        agendaOpen_ = false;
        agendaAsked_.clear();
        agenda_.jump(0.0f);
    }
    devicesOpen_ = false;
    if (popup_ == Popup::Audio) appScroll_ = 0;
}

void Interaction::toggleDevices(Devices devices) {
    devicesOpen_ = !(devicesOpen_ && devices_ == devices);
    if (!devicesOpen_) return;
    // Moving to the other button, the list starts over there.
    if (devices_ != devices) deviceList_.jump(0.0f);
    devices_ = devices;
    deviceScroll_ = 0;
}

void Interaction::setTray(const std::vector<TrayItem>& items) {
    // Icons that were there when the bar appeared do not animate in.
    const bool initial = !hasTray_;
    hasTray_ |= !items.empty();

    for (TrayView& view : tray_) view.present.setTarget(0.0f);
    for (const TrayItem& item : items) {
        auto view = std::ranges::find_if(
            tray_, [&](const TrayView& v) { return v.item.key == item.key; });
        if (view == tray_.end()) {
            view = tray_.insert(tray_.end(),
                                {item, Spring(theme::springFastSpatial, initial ? 1.0f : 0.0f)});
        }
        view->item = item;
        view->present.setTarget(1.0f);
    }

    if (popup_ == Popup::Tray && std::ranges::none_of(items, [&](const TrayItem& item) {
            return item.key == menuItem_ && item.hasMenu;
        }))
        closeMenu();
}

void Interaction::openMenu(const std::string& key) {
    if (popup_ == Popup::Tray && menuItem_ == key) return;
    menuItem_ = key;
    menuPath_.clear();
    menuScroll_ = 0;
    menuSlide_.jump(0.0f);
    popup_ = Popup::Tray;
    devicesOpen_ = false;
    updateTargets();
}

void Interaction::closeMenu() {
    if (popup_ != Popup::Tray) return;
    popup_ = Popup::None;
    updateTargets();
}

void Interaction::closePopup() {
    if (popup_ == Popup::None) return;
    popup_ = Popup::None;
    devicesOpen_ = false;
    updateTargets();
}

void Interaction::trimMenuPath(std::size_t depth) {
    if (depth >= menuPath_.size()) return;
    menuPath_.resize(depth);
    menuScroll_ = 0;
}

void Interaction::setMenuHeight(float height) {
    if (height == menuHeight_.target()) return;
    // While nobody can see it, the popup takes its new size at once.
    if (trayPopup_.value() < 0.01f) menuHeight_.jump(height);
    menuHeight_.setTarget(height);
}

bool Interaction::scrollMenu(int steps, int hidden) {
    const int before = menuScroll_;
    menuScroll_ = std::clamp(menuScroll_ + steps, 0, std::max(0, hidden));
    return menuScroll_ != before;
}

Control Interaction::dragged() const {
    return pressed_.kind == ControlKind::Level ? pressed_ : Control{};
}

void Interaction::setHubOpen(bool open) {
    hubShown_ = open;
    hubOpen_.setTarget(open ? 1.0f : 0.0f);
}

void Interaction::setApps(int count, int shown) {
    const auto rows = static_cast<float>(std::min(count, shown));
    appScroll_ = std::clamp(appScroll_, 0, std::max(0, count - shown));
    if (rows == appRows_.target()) return;
    // While nobody can see it, the popup takes its new size at once.
    if (popup_ != Popup::Audio && audioPopup_.resting()) {
        appRows_.jump(rows);
    }
    appRows_.setTarget(rows);
}

bool Interaction::scrollApps(int steps, int hidden) {
    const int before = appScroll_;
    appScroll_ = std::clamp(appScroll_ + steps, 0, std::max(0, hidden));
    return appScroll_ != before;
}

bool Interaction::scrollAgenda(int steps, int hidden) {
    const int before = agendaScroll_;
    agendaScroll_ = std::clamp(agendaScroll_ + steps, 0, std::max(0, hidden));
    return agendaScroll_ != before;
}

bool Interaction::scrollDevices(int steps, int hidden) {
    const int before = deviceScroll_;
    deviceScroll_ = std::clamp(deviceScroll_ + steps, 0, std::max(0, hidden));
    return deviceScroll_ != before;
}

// The new month slides in from the side it lies on.
void Interaction::showMonth(int offset) {
    offset = std::clamp(offset, -furthestMonth, furthestMonth);
    if (offset == monthOffset_) return;
    monthSlide_.jump(offset > monthOffset_ ? 1.0f : -1.0f);
    monthOffset_ = offset;
}

void Interaction::setWorkspaces(const std::vector<WorkspaceItem>& items) {
    // The first list appears as it is; later changes animate.
    const bool initial = !hasWorkspaces_;
    hasWorkspaces_ |= !items.empty();

    for (WorkspaceView& view : workspaces_) {
        view.present.setTarget(0.0f);
        view.selected.setTarget(0.0f);
        view.item.active = false;
    }

    for (const WorkspaceItem& item : items) {
        auto view = std::ranges::find_if(
            workspaces_, [&](const WorkspaceView& v) { return v.item.key == item.key; });
        if (view == workspaces_.end()) {
            view = workspaces_.insert(
                workspaces_.end(),
                {item, Spring(theme::springFastSpatial, initial ? 1.0f : 0.0f),
                 Spring(theme::springFastSpatial, initial && item.active ? 1.0f : 0.0f)});
        }
        view->item = item;
        view->present.setTarget(1.0f);
        view->selected.setTarget(item.active ? 1.0f : 0.0f);
    }

    std::ranges::sort(workspaces_, [](const WorkspaceView& a, const WorkspaceView& b) {
        return a.item.before(b.item);
    });
}

void Interaction::setWindow(const std::optional<WindowItem>& item,
                            std::shared_ptr<const Image> icon, float titleWidth) {
    if (!item) {
        windowPresent_.setTarget(0.0f);
        return;
    }
    // The first one appears at its size; later ones morph from the last.
    if (!window_ || (windowPresent_.resting() && windowPresent_.value() == 0.0f))
        windowTitle_.jump(titleWidth);
    window_ = WindowView{*item, std::move(icon)};
    windowTitle_.setTarget(titleWidth);
    windowPresent_.setTarget(1.0f);
}

void Interaction::setPlaying(bool playing) {
    if (playing == isPlaying_) return;
    isPlaying_ = playing;
    updateTargets();
}

void Interaction::setLyrics(bool shown) {
    if (shown == hasLyrics_) return;
    hasLyrics_ = shown;
    updateTargets();
}

void Interaction::setLyricIndex(float index, std::uint64_t id) {
    if (id != lyricsId_) {
        lyricsId_ = id;
        lyricPosition_.jump(index);
        lyricScrollTarget_ = 0;
        lyricScroll_.jump(0);
    }
    lyricPosition_.setTarget(index);
}

void Interaction::scrollLyrics(float pixels, float least, float most) {
    lyricScrollTarget_ = std::clamp(lyricScrollTarget_ + pixels, std::min(least, 0.0f),
                                    std::max(most, 0.0f));
    lyricScrolledAt_ = std::chrono::steady_clock::now();
    lyricScroll_.setTarget(lyricScrollTarget_);
}

namespace {
constexpr auto lyricsGlideDelay = std::chrono::milliseconds(4000);
}

int Interaction::lyricsGlideWait() const {
    if (lyricScrollTarget_ == 0.0f) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(
        lyricScrolledAt_ + lyricsGlideDelay - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

bool Interaction::lyricsGlideBack() {
    if (lyricsGlideWait() != 0) return false;
    lyricScrollTarget_ = 0;
    lyricScroll_.setTarget(0);
    return true;
}

void Interaction::resyncLyrics() {
    lyricScrollTarget_ = 0;
    lyricScroll_.setTarget(0);
}

void Interaction::setVisualizer(bool shown) {
    if (shown == hasVisualizer_) return;
    hasVisualizer_ = shown;
    updateTargets();
}

void Interaction::setMediaPresent(bool present) {
    if (!mediaKnown_) {
        // The first answer is the starting state: no growing in at startup.
        mediaKnown_ = true;
        hasMedia_ = present;
        mediaPresent_.jump(present ? 1.0f : 0.0f);
        updateTargets();
        return;
    }
    if (present == hasMedia_) return;
    hasMedia_ = present;
    updateTargets();
}

void Interaction::updateTargets() {
    // Make sure the controls in use have springs, then aim all of them.
    if (isClickable(hovered_) || hovered_.kind == ControlKind::Privacy) buttons_[hovered_];
    for (auto& [control, button] : buttons_) {
        const bool over = control == hovered_;
        button.hover.setTarget(over ? 1.0f : 0.0f);
        button.press.setTarget(over && control == pressed_ ? 1.0f : 0.0f);
    }
    clockPopup_.setTarget(popup_ == Popup::Clock ? 1.0f : 0.0f);
    forecast_.setTarget(popup_ == Popup::Clock && forecastOpen_ ? 1.0f : 0.0f);
    agenda_.setTarget(popup_ == Popup::Clock && agendaOpen_ ? 1.0f : 0.0f);
    daySlide_.setTarget(0.0f);
    mediaPopup_.setTarget(popup_ == Popup::Media ? 1.0f : 0.0f);
    audioPopup_.setTarget(popup_ == Popup::Audio ? 1.0f : 0.0f);
    powerPopup_.setTarget(popup_ == Popup::Power ? 1.0f : 0.0f);
    deviceList_.setTarget(devicesOpen_ ? 1.0f : 0.0f);
    trayPopup_.setTarget(popup_ == Popup::Tray ? 1.0f : 0.0f);
    playing_.setTarget(isPlaying_ ? 1.0f : 0.0f);
    visualizer_.setTarget(hasVisualizer_ ? 1.0f : 0.0f);
    mediaPresent_.setTarget(hasMedia_ ? 1.0f : 0.0f);
    lyrics_.setTarget(hasLyrics_ ? 1.0f : 0.0f);
    lyricScroll_.setTarget(lyricScrollTarget_);
}

void Interaction::advance(float seconds) {
    for (auto& [control, button] : buttons_) {
        button.hover.step(seconds);
        button.press.step(seconds);
    }
    for (WorkspaceView& view : workspaces_) {
        view.present.step(seconds);
        view.selected.step(seconds);
    }
    windowPresent_.step(seconds);
    windowTitle_.step(seconds);
    clockPopup_.step(seconds);
    mediaPopup_.step(seconds);
    playing_.step(seconds);
    lyricGrow_.step(seconds);
    workspaceHover_.step(seconds);
    monthSlide_.step(seconds);
    forecast_.step(seconds);
    agenda_.step(seconds);
    daySlide_.step(seconds);
    visualizer_.step(seconds);
    mediaPresent_.step(seconds);
    lyrics_.step(seconds);
    lyricPosition_.step(seconds);
    lyricScroll_.step(seconds);
    audioPopup_.step(seconds);
    powerPopup_.step(seconds);
    hubOpen_.step(seconds);
    deviceList_.step(seconds);
    appRows_.step(seconds);
    trayPopup_.step(seconds);
    menuHeight_.step(seconds);
    menuSlide_.step(seconds);
    for (TrayView& view : tray_) view.present.step(seconds);

    // Forget what has finished disappearing.
    std::erase_if(buttons_, [this](const auto& entry) {
        const auto& [control, button] = entry;
        return control != hovered_ && button.hover.resting() && button.press.resting() &&
               button.hover.value() == 0.0f;
    });
    std::erase_if(workspaces_, [](const WorkspaceView& view) {
        return view.present.target() == 0.0f && view.present.resting();
    });
    std::erase_if(tray_, [](const TrayView& view) {
        return view.present.target() == 0.0f && view.present.resting();
    });
}

bool Interaction::moving() const {
    const auto active = [](const Spring& spring) { return !spring.resting(); };
    return std::ranges::any_of(buttons_,
                               [&](const auto& entry) {
                                   return active(entry.second.hover) || active(entry.second.press);
                               }) ||
           std::ranges::any_of(workspaces_,
                               [&](const WorkspaceView& view) {
                                   return active(view.present) || active(view.selected);
                               }) ||
           active(windowPresent_) || active(windowTitle_) ||
           active(clockPopup_) || active(mediaPopup_) || active(playing_) || active(lyricGrow_) || active(workspaceHover_) ||
           active(monthSlide_) || active(forecast_) || active(agenda_) || active(daySlide_) || active(visualizer_) || active(mediaPresent_) || active(lyrics_) ||
           active(lyricPosition_) || active(lyricScroll_) || active(audioPopup_) || active(powerPopup_) ||
           active(deviceList_) || active(appRows_) || active(hubOpen_) ||
           active(trayPopup_) ||
           active(menuHeight_) || active(menuSlide_) ||
           std::ranges::any_of(tray_,
                               [&](const TrayView& view) { return active(view.present); });
}

float Interaction::hoverAmount(const Control& control) const {
    const auto found = buttons_.find(control);
    return found == buttons_.end() ? 0.0f : found->second.hover.value();
}

float Interaction::pressAmount(const Control& control) const {
    const auto found = buttons_.find(control);
    return found == buttons_.end() ? 0.0f : found->second.press.value();
}
