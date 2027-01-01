// The dock, the desktop and their icons.
#include "../app.hpp"

#include <algorithm>
#include <chrono>
#include <utility>

#include "../settings.hpp"
#include "../steamicons.hpp"

void App::watchDesktop() {
    loop_.service<DeskFolder>(deskFolder_, [this](DeskFolder& folder) {
        if (folder.process()) deskChanged();
    });
    loop_.service<ArtLoader>(art_, [this](ArtLoader& art) {
        if (art.collect()) {
            redrawSoon();
            deskChanged();  // small pictures of files, and icons of games
            if (dockModel_) dockModel_->changed();
        }
        if (capture_) capture_->picturesChanged();
    });
    loop_.wait([this] { return desktopWait(); });
    loop_.wait([this] { return iconWait(); });
    loop_.after([this] {
        tickDesktop();
        tickIcons();
    });
}

void App::dockChanged() {
    for (auto& output : outputs_)
        if (output->dock) output->dock->changed();
}

int App::monitorWidth(const std::string& monitor) const {
    for (const auto& output : outputs_)
        if (output->name == monitor && output->catcher) return output->catcher->width();  // it covers all of it
    return 0;
}

Desk* App::deskOn(const std::string& monitor) const {
    if (monitor.empty()) return nullptr;
    for (const auto& output : outputs_)
        if (output->name == monitor) return output->desk.get();
    return nullptr;
}

// Laid out and drawn at the end of the round: this is asked for from within drawing too.
void App::deskChanged() { deskDirty_ = true; }

void App::deskPressed() {
    dismissBars();
    if (panel_) panel_->close();
}

float App::workTop() const {
    if (!atBottom_) return static_cast<float>(theme::barHeight + theme::barMargin);
    return Settings::get().dock() == static_cast<int>(DockMode::Always) ? static_cast<float>(Dock::depth) : 0.0f;
}

void App::arrangeDesk() {
    if (!deskFolder_) return;
    std::vector<DeskFolder::Grid> grids;
    for (const auto& output : outputs_) {
        if (!output->desk) continue;
        const auto grid = output->desk->grid();
        if (!grid) return;  // it will say soon; until then nothing jumps about
        grids.push_back(*grid);
    }
    deskFolder_->arrange(grids);
}

int App::desktopWait() const {
    if (deskDirty_) return 0;
    int wait = dockModel_ ? dockModel_->timeout() : -1;
    for (const auto& output : outputs_) {
        const int soon = output->dock ? output->dock->timeout() : -1;
        if (soon >= 0) wait = wait < 0 ? soon : std::min(wait, soon);
    }
    return wait;
}

// Docks and desktops come and go with the settings and the monitors.
void App::tickDesktop() {
    const auto mode = static_cast<DockMode>(Settings::get().dock());
    const bool icons = Settings::get().desktopIcons();
    const bool windowsChanged = wm_ && wm_->takeWindowsChanged();
    if (const int size = Settings::get().desktopIconSize(); std::exchange(deskIconSize_, size) != size) {
        // Made again, large enough.
        bigIcons_.reset();
        bigAppIcons_.reset();
        if (deskFolder_) deskFolder_->forgetIcons();
        deskChanged();
    }
    if (mode != DockMode::Off && !dockModel_) {
        dockModel_ = std::make_unique<DockModel>(*this);
        dockModel_->refresh();
    }
    if (icons && !deskFolder_) deskFolder_ = std::make_unique<DeskFolder>();
    bool other = false;
    for (auto& output : outputs_) {
        // A monitor says its name after it is there; places on the desktop go by it.
        if (output->name == "output" && wl_output_get_version(output->handle) >= WL_OUTPUT_NAME_SINCE_VERSION) continue;
        if (output->dock && (output->dock->gone() || output->dock->mode() != mode)) {
            output->dock.reset();
            if (dockModel_) dockModel_->changed();
        }
        if (mode != DockMode::Off && !output->dock)
            output->dock = std::make_unique<Dock>(*this, output->handle, output->name, mode);
        if (output->desk && (!icons || output->desk->gone())) {
            output->desk.reset();
            other = true;
        }
        if (icons && !output->desk) {
            output->desk = std::make_unique<Desk>(*this, output->handle, output->name);
            other = true;
        }
        const float room = mode == DockMode::WhenEmpty ? static_cast<float>(Dock::depth) : 0.0f;
        if (output->desk) output->desk->setInset(atBottom_ ? room : 0, atBottom_ ? 0 : room);
    }
    if (other) deskChanged();
    if (mode == DockMode::Off) dockModel_.reset();
    if (!icons && deskFolder_) {
        deskFolder_.reset();
        deskState_ = {};
    }
    if (dockModel_) {
        if (windowsChanged) dockModel_->changed();
        if (dockModel_->tick()) dockChanged();
        for (auto& output : outputs_)
            if (output->dock) output->dock->tick();
    }
    if (menu_ && menu_->finished()) menu_.reset();
    // Only once it is gone the pointer comes back to the dock below.
    if (!menu_ && deferred_.empty())
        for (auto& output : outputs_)
            if (output->dock) output->dock->menuClosed();
    if (deskFolder_ && !deskState_.renameSoon.empty()) {
        const DeskFile* file = deskFolder_->find(deskState_.renameSoon);
        Desk* desk = file ? deskOn(file->monitor) : nullptr;
        if (desk) desk->startRename(std::exchange(deskState_.renameSoon, {}));
    }
    if (const DeskFile* file = deskFolder_ ? deskFolder_->find(deskState_.renaming) : nullptr; !file || lock_) {
        // Done, or the file went away while its name was typed.
        deskState_.renaming.clear();
        typing_.reset();
    } else if (!typing_) {
        for (const auto& output : outputs_)
            if (output->name == file->monitor) typing_ = std::make_unique<KeyHold>(*this, output->handle, output->name);
    }
    if (std::exchange(deskDirty_, false)) {
        arrangeDesk();
        for (auto& output : outputs_)
            if (output->desk) output->desk->requestRedraw();
    }
}

std::shared_ptr<const Image> App::steamIcon(const std::string& game, bool& settled) {
    // The one Steam installed, the one it knows (here or on its server), and what else it has of the game.
    if (std::shared_ptr<const Image> icon = bigIcon("steam_icon_" + game)) return icon;
    if (const std::string url = steamIconUrl(game); !url.empty()) {
        if (std::shared_ptr<const Image> icon = art_->get(url)) {
            if (icon->size >= smallestLarge) return icon;
            // Some games have only a tiny one: their cover looks better.
            const std::shared_ptr<const Image> other = bigAppIcon("steam_app_" + game);
            return other && other->size > icon->size ? other : icon;
        }
        // Not to be had at the moment (the network may come up after the shell): asked again later, a few times.
        settled = false;
        if (!art_->loading(url)) {
            const auto now = std::chrono::steady_clock::now();
            IconRetry& retry = iconRetries_[url];
            if (retry.at == std::chrono::steady_clock::time_point{}) {
                retry.at = now + std::chrono::seconds(std::min(20 << retry.tries, 1200));
            } else if (now >= retry.at) {
                retry.at = {};
                ++retry.tries;
                art_->retry(url);
                art_->get(url);
            }
            if (retry.tries >= 8) settled = true;
        }
    }
    return bigAppIcon("steam_app_" + game);
}

std::shared_ptr<const Image> App::entryIcon(const DesktopApp& entry, bool& settled) {
    settled = true;
    std::shared_ptr<const Image> icon;
    const std::string game = steamGameIn(entry.exec);
    // An icon someone picked for it stays.
    if (!game.empty() && (entry.icon.empty() || entry.icon == "steam" || entry.icon == "steam_icon_" + game)) icon = steamIcon(game, settled);
    if (!icon) icon = bigIcon(entry.icon);
    if (!icon && !entry.id.empty()) icon = bigAppIcon(entry.id);
    return icon;
}

int App::iconWait() const {
    int wait = -1;
    for (const auto& [url, retry] : iconRetries_) {
        if (retry.tries >= 8 || retry.at == std::chrono::steady_clock::time_point{}) continue;
        const auto left = std::chrono::ceil<std::chrono::milliseconds>(retry.at - std::chrono::steady_clock::now()).count();
        // One that nobody shows any more is not waited for over and over.
        const int ms = static_cast<int>(std::max<std::int64_t>(left, 0));
        if (left > -1000) wait = wait < 0 ? ms : std::min(wait, ms);
    }
    return wait;
}

void App::tickIcons() {
    const auto now = std::chrono::steady_clock::now();
    bool due = false;
    for (auto& [url, retry] : iconRetries_)
        if (retry.tries < 8 && retry.at != std::chrono::steady_clock::time_point{} && now >= retry.at && !retry.told) due = retry.told = true;
        else if (now < retry.at) retry.told = false;
    if (!due) return;
    deskChanged();
    if (dockModel_) dockModel_->changed();
    redrawAll();
}

void App::openFolder(const std::string& path) {
    // The system's choice if that is a file manager, else the one started most from here.
    const std::string usual = usualFolderProgram();
    const LauncherPrefs prefs;
    std::optional<DesktopApp> chosen;
    for (DesktopApp& app : scanApplications()) {
        if (!app.fileManager) continue;
        if (app.id == usual) {
            chosen = std::move(app);
            break;
        }
        if (!chosen || prefs.frecency(app.id) > prefs.frecency(chosen->id)) chosen = std::move(app);
    }
    if (!chosen || !launchApplication(*chosen, path)) launchCommand({"xdg-open", path});
}
