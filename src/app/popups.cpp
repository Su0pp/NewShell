// What opens over the desktop and goes again: the control centre, the launcher and the others.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <utility>

#include "../settings.hpp"

using namespace std::chrono_literals;

void App::watchPopups() {
    loop_.before([this] {
        if (notifications_ && notifications_->process()) notificationsChanged();
    });
    loop_.service(notifications_);
    loop_.wait([this] { return osd_ ? osd_->timeout() : -1; });
    // The launcher, and what it searches in.
    for (const int which : {0, 1}) loop_.watch([this, which] { return Loop::Watch{clipboard_ ? clipboard_->fd(which) : -1}; });
    loop_.wait([this] { return clipboard_ ? clipboard_->timeout() : -1; });
    loop_.service(words_);
    loop_.service<Files>(files_, [this](Files& files) {
        if (!files.collect() || !launcher_ || !launcher_->isOpen()) return;
        launcher_->filesChanged();
        redrawSoon();
    });
    loop_.wait([this] { return launcher_ ? launcher_->blinkWait() : -1; });
    loop_.wait([this] { return overview_ ? overview_->timeout() : -1; });
    loop_.wait([this] { return backdropCapture_ ? millisecondsUntil(backdropDeadline_) : -1; });
    // The settings window, and the monitors it sets up.
    loop_.service(displays_);
    loop_.wait([this] { return configAt_ ? 50 : -1; });
    loop_.wait([this] { return settingsWindow_ ? settingsWindow_->blinkWait() : -1; });
    loop_.after([this] { tickPopups(); });
}

// They follow what they show, and go once they have slid out: here, outside their own drawing.
void App::tickPopups() {
    if (osd_) {
        osd_->update();
        if (osd_->finished()) osd_.reset();
    }
    if (clipboard_ && clipboard_->collect() && launcher_ && launcher_->isOpen()) {
        launcher_->clipboardChanged();
        redrawSoon();
    }
    if (words_ && words_->collect() && launcher_ && launcher_->isOpen()) {
        launcher_->wordsChanged();
        redrawSoon();
    }
    if (launcher_) launcher_->blinkTick();
    tickSettings();
    if (panel_ && panel_->finished()) {
        panel_.reset();
        redrawSoon();
        notificationsChanged();  // toasts that waited for it can show now
    }
    if (switcher_ && switcher_->finished()) switcher_.reset();
    if (launcher_ && launcher_->finished()) launcher_.reset();
    if (backdropCapture_ && (backdropCapture_->finished() || std::chrono::steady_clock::now() >= backdropDeadline_)) finishOverview();
    if (overview_) {
        overview_->tick();
        if (overview_->finished()) overview_.reset();
    }
    if (toasts_ && toasts_->finished()) toasts_.reset();
}

void App::togglePanel(Output& output) {
    if (panel_) {
        if (panel_->outputName() == output.name) {
            if (panel_->isOpen()) {
                panel_->close();
            } else if (!panel_->closedByClickRecently()) {
                // The click that just closed it must not open it again.
                dismissBars();
                panel_->reopen();
            }
            return;
        }
        panel_.reset();  // it was on another monitor
    }
    dismissBars();
    // The list shows them now.
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
    panel_ = std::make_unique<Panel>(*this, output.handle, output.name);
    redrawAll();
}

void App::closePanel() {
    if (panel_) panel_->close();
}

void App::notificationsChanged() {
    // Toasts show while there is one to show and the control centre is away.
    const bool wanted = notifications_ && !panel_ && !notifications_->toasts().empty();
    if (wanted && !toasts_) {
        Output* chosen = focusedOutput();
        if (chosen) toasts_ = std::make_unique<Toasts>(*this, chosen->handle, chosen->name);
    } else if (toasts_) {
        toasts_->requestRedraw();
    }
    redrawAll();  // the hub button's dot
}

void App::showOsd(const OsdEvent& event) {
    if (lock_) return;  // the lock screen has its own indicators
    Output* chosen = focusedOutput();
    if (!chosen) return;
    if (osd_ && osd_->outputName() != chosen->name) osd_.reset();  // the focus moved
    if (!osd_) osd_ = std::make_unique<Osd>(*this, chosen->handle, chosen->name);
    osd_->show(event);
}

void App::say(const std::string& glyph, const std::string& title, const std::string& text) {
    OsdEvent event;
    event.glyph = glyph;
    event.title = title;
    event.subtitle = text;
    showOsd(event);
}

void App::openSwitcher(const std::string& requested) {
    std::string name = requested;
    if (name.empty() && wm_) name = wm_->focusedMonitor();
    Output* chosen = outputOrFirst(name);
    if (!chosen) return;
    launcher_.reset();
    if (switcher_) {
        if (switcher_->isOpen() && switcher_->outputName() == chosen->name) {
            switcher_->close();
            return;
        }
        switcher_.reset();
    }
    overview_.reset();
    backdropCapture_.reset();
    dismissBars();
    if (panel_) panel_->close();
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
    switcher_ = std::make_unique<Switcher>(*this, chosen->handle, chosen->name, outputNames());
    redrawAll();
}

void App::clearForFullScreen() {
    launcher_.reset();
    switcher_.reset();
    dismissBars();
    if (panel_) panel_->close();
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
}

void App::openOverview(bool cycle) {
    if (!wm_) {
        std::fprintf(stderr, "the overview needs Hyprland: it lists windows and workspaces through it\n");
        return;
    }
    if (backdropCapture_) {
        // Pressed again while the screen is being copied: that was a change of mind.
        if (!cycle) backdropCapture_.reset();
        return;
    }
    if (overview_) {
        if (overview_->isOpen()) {
            if (cycle) {
                overview_->cycle();
            } else {
                overview_->close();
            }
            return;
        }
        overview_.reset();
    }
    Output* chosen = focusedOutput();
    if (!chosen) return;
    clearForFullScreen();
    captureWindows();
    if (screencopy_ && shm_) {
        // The desktop is copied first, while nothing of the overview is on it; the overview
        // opens when the copy is there (or after half a second without it).
        backdropCapture_ = std::make_unique<OutputCapture>(shm_, shmFormats_, screencopy_, chosen->handle);
        backdropOutput_ = chosen->name;
        backdropDeadline_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
        return;
    }
    overview_ = std::make_unique<Overview>(*this, chosen->handle, chosen->name, nullptr);
    redrawAll();
}

void App::finishOverview() {
    std::shared_ptr<const Image> backdrop;
    if (backdropCapture_->finished() && backdropCapture_->frame().data) {
        const OutputCapture::Frame& frame = backdropCapture_->frame();
        // Shrunk first and blurred small: the picture is stretched back up, which smooths it further.
        if (std::shared_ptr<Image> small = capture::toImage(frame.data, frame.width, frame.height, frame.stride,
                                                             frame.format, frame.flipped, 256, newImageId(), 1)) {
            capture::blur(*small, 3, 3);
            backdrop = std::move(small);
        }
    }
    backdropCapture_.reset();
    Output* chosen = nullptr;
    for (auto& output : outputs_) {
        if (output->name == backdropOutput_) chosen = output.get();
    }
    if (!chosen || lock_) return;
    overview_ = std::make_unique<Overview>(*this, chosen->handle, chosen->name, std::move(backdrop));
    redrawAll();
}

void App::closeLauncher() {
    if (launcher_) launcher_->close();
}

void App::openLauncher(const std::string& requested, const std::string& query) {
    std::string name = requested;
    if (name.empty() && wm_) name = wm_->focusedMonitor();
    Output* chosen = outputOrFirst(name);
    if (!chosen) return;
    if (launcher_) {
        if (launcher_->isOpen()) {
            // The same key again closes; a different one switches over.
            if (query.empty() || launcher_->query().starts_with(query)) launcher_->close();
            else launcher_->show(query);
            return;
        }
        launcher_.reset();
    }
    overview_.reset();
    capture_.reset();
    backdropCapture_.reset();
    dismissBars();
    if (panel_) panel_->close();
    switcher_.reset();
    if (notifications_) notifications_->hideAllToasts();
    if (toasts_) toasts_->hideAll();
    if (song_) song_->hide();
    launcher_ = std::make_unique<Launcher>(*this, chosen->handle, chosen->name, query.empty() ? query : query + " ");
    redrawAll();
}

void App::dismissBars() {
    for (auto& output : outputs_) {
        if (output->bar) output->bar->dismiss();
    }
}

void App::dismissPopups() {
    if (greeter_) {
        greeter_->escape();
        return;
    }
    if (lock_) {
        lock_->clear();
        return;
    }
    if (prompt_ && prompt_->isOpen()) {
        prompt_->dismiss();
        syncPrompt(true);
        return;
    }
    if (!shareAreas_.empty()) {
        shareAreas_.clear();
        if (share_) share_->hide(false);
        return;
    }
    if (share_ && share_->isOpen()) {
        share_->escape();
        return;
    }
    if (picking()) {
        closePicker();
        return;
    }
    if (menu_ && menu_->isOpen()) {
        menu_->close();
        return;
    }
    if (typing_) {
        if (Desk* desk = deskOn(typing_->outputName())) desk->escape();
        return;
    }
    if (settingsWindow_ && settingsKeyboard_) {
        settingsWindow_->dismiss();
        return;
    }
    if (launcher_) launcher_->dismiss();
    if (switcher_) switcher_->dismiss();
    if (overview_) overview_->dismiss();
    if (capture_) capture_->dismiss();
    if (scroll_ && !launcher_ && !switcher_ && !overview_ && !panel_) scroll_->cancel();
    if (panel_) panel_->dismiss();
    for (auto& output : outputs_) {
        if (output->bar) output->bar->dismiss();
    }
    if (Desk* desk = deskOn(deskKeyboard_)) desk->escape();
}

void App::openMenu(const std::string& monitor, float x, float y, bool fromBottom, std::vector<MenuEntry> entries) {
    if (lock_ || entries.empty()) return;
    for (const auto& output : outputs_) {
        if (output->name != monitor) continue;
        // Asked for from within that surface's own events: made once those are over.
        defer([this, monitor, x, y, fromBottom, entries = std::move(entries)] {
            for (const auto& found : outputs_)
                if (found->name == monitor) menu_ = std::make_unique<ContextMenu>(*this, found->handle, monitor, x, y, fromBottom, entries);
        });
        return;
    }
}

void App::openSettings(bool toggle) {
    if (!windowShell_ || lock_) return;
    if (settingsWindow_) {
        // A window that is open somewhere else comes to the front; the compositor finds it.
        if (toggle && settingsKeyboard_) {
            settingsWindow_->close();
            return;
        }
        if (wm_) {
            for (const auto& client : wm_->clients())
                if (client.appId == SettingsWindow::appId) wm_->focusClient(client.address);
        }
        return;
    }
    closePanel();
    if (displays_) displays_->look();
    settingsWindow_ = std::make_unique<SettingsWindow>(*this);
}

void App::forgetDisplays() {
    if (!displays_) return;
    displays_->forget();
    // The compositor has to notice first that this let go of the monitors.
    configAt_ = std::chrono::steady_clock::now() + 250ms;
}

void App::settingChanged(const std::string& key) {
    if (key.starts_with("clipboard")) clipboard_->applyLimits();
    redrawAll();
}

// The monitors' setup and the window that shows it.
void App::tickSettings() {
    if (displays_) {
        displays_->process();
        if (wm_ && wm_->takeReloaded()) displays_->configReloaded();
        displays_->tick();
        if (configAt_ && std::chrono::steady_clock::now() >= *configAt_) {
            configAt_.reset();
            if (wm_) wm_->reloadConfig();
            displays_->lookSoon();
        }
    }
    if (!settingsWindow_) return;
    if (settingsWindow_->closed()) {
        settingsKeyboard_ = false;
        settingsWindow_.reset();
        trimAt_ = std::chrono::steady_clock::now() + 2s;
        return;
    }
    static unsigned settingsSeen = 0;
    const unsigned revision = displays_ ? displays_->revision() : 0;
    const bool counting = displays_ && displays_->state() == Displays::State::Trial;
    if (revision != displaysSeen_ || Settings::get().revision() != settingsSeen || counting) {
        displaysSeen_ = revision;
        settingsSeen = Settings::get().revision();
        settingsWindow_->refresh();
    }
    settingsWindow_->blinkTick();
}

void App::keyboardMoved(const wl_surface* surface) {
    std::string desktop;
    for (const auto& output : outputs_)
        if (output->desk && surface && output->desk->surface() == surface) desktop = output->name;
    if (desktop != deskKeyboard_) {
        Desk* before = deskOn(deskKeyboard_);
        deskKeyboard_ = desktop;
        if (before) before->keyboard(false);
    }
    const bool here = settingsWindow_ && surface && settingsWindow_->surface() == surface;
    if (here == settingsKeyboard_) return;
    settingsKeyboard_ = here;
    if (settingsWindow_) settingsWindow_->keyboard(here);
}

void App::typed(const KeyPress& press) {
    if (greeter_) {
        greeter_->typed(press);
        return;
    }
    if (lock_) {
        lock_->typed(press);
        return;
    }
    if (prompt_ && prompt_->isOpen()) {
        prompt_->typed(press);
        return;
    }
    if (!shareAreas_.empty()) {
        for (const auto& area : shareAreas_) area->typed(press);  // only one has an area
        return;
    }
    if (share_ && share_->isOpen()) {
        share_->typed(press);
        return;
    }
    if (!pickers_.empty()) {
        // The one the pointer is on; the keyboard may be with another.
        for (const auto& picker : pickers_)
            if (picker->pointed() || picker == pickers_.back()) {
                picker->typed(press);
                break;
            }
        return;
    }
    if (menu_ && menu_->isOpen()) {
        menu_->typed(press);
        return;
    }
    if (typing_) {
        if (Desk* desk = deskOn(typing_->outputName())) desk->typed(press);
        return;
    }
    if (settingsWindow_ && settingsKeyboard_) {
        settingsWindow_->typed(press);
        return;
    }
    if (launcher_ && launcher_->isOpen()) {
        launcher_->typed(press);
        return;
    }
    if (switcher_ && switcher_->isOpen()) {
        switcher_->typed(press);
        return;
    }
    if (overview_ && overview_->isOpen()) {
        overview_->typed(press);
        return;
    }
    if (capture_ && capture_->isOpen()) {
        capture_->typed(press);
        return;
    }
    if (scroll_) {
        scroll_->typed(press);
        return;
    }
    if (panel_) {
        panel_->typed(press);
        return;
    }
    if (Desk* desk = deskOn(deskKeyboard_)) desk->typed(press);
}
