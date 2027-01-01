#pragma once

#include <chrono>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "capture.hpp"
#include "desktop.hpp"
#include "shell_window.hpp"
#include "spring.hpp"
#include "wm.hpp"

// What the dock's setting says (the numbers are the choices' order).
enum class DockMode { Off, Always, WhenEmpty, Hover };

// An app in the dock: pinned, or running, or both.
struct DockApp {
    std::string key;   // the desktop entry's id, or "class:" and what its windows call themselves
    std::string name;
    std::optional<DesktopApp> app;  // nothing for windows no entry is known for
    std::shared_ptr<const Image> icon;
    bool pinned = false, focused = false;
    std::vector<WindowManager::Client> windows;  // in the order they were opened, as far as known
};

// What every monitor's dock shows. The pins are kept in ~/.local/state/newshell/dock.json; they start out as the
// launcher's favourites.
class DockModel {
public:
    explicit DockModel(App& app);

    const std::vector<DockApp>& apps() const { return apps_; }
    const DockApp* find(const std::string& key) const;
    // Windows came or went: they are listed again soon.
    void changed() { dirty_ = true; }
    int timeout() const;
    // Lists them when it is time to; true if the dock looks different.
    bool tick();
    bool refresh();

    // The workspace a monitor shows has windows on it.
    bool covered(const std::string& monitor) const;

    void launch(const std::string& key);
    // A click: starts it, goes to its window, or to its next one. `step` goes backwards with -1.
    void activate(const std::string& key, int step = 1);
    bool pinnable(const std::string& key) const;
    bool pinned(const std::string& key) const;
    void setPinned(const std::string& key, bool pin);
    // Pins it at a position among the pins (moves it there when it is pinned already).
    void pinAt(const std::string& key, std::size_t position);
    void reload();  // a backup was restored

private:
    void scan();
    void read();
    void save() const;
    const DesktopApp* entryFor(const std::string& appId) const;
    const DesktopApp* entry(const std::string& id) const;
    std::shared_ptr<const Image> iconFor(const DockApp& app, int pid);

    App& app_;
    std::string file_;
    std::vector<std::string> pins_;
    std::vector<DesktopApp> entries_;
    std::map<std::string, std::size_t> byName_, byProgram_;
    std::chrono::steady_clock::time_point scanned_{}, listed_{};
    std::vector<std::string> seen_;  // window addresses, oldest first
    std::vector<DockApp> apps_;
    std::vector<std::string> covered_;
    std::map<std::string, std::shared_ptr<const Image>> icons_;
    bool dirty_ = true;
};

// The dock of one monitor, at the edge the bar is not on.
class Dock : public ShellWindow {
public:
    Dock(App& app, wl_output* output, std::string outputName, DockMode mode);

    DockMode mode() const { return mode_; }
    const std::string& outputName() const { return outputName_; }
    // How much of the monitor's edge it takes, away from the edge.
    static constexpr int depth = static_cast<int>(dock::depth);
    static constexpr int usualWidth = 1280;

    int timeout() const;
    void tick();
    void changed();  // the model did
    bool previewing() const { return popupOpen_ && cards_; }
    void capturesArrived(const std::vector<WindowCapture::Result>& results);
    void menuClosed();

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    void pointerMiddle() override;
    void pointerScrolled(int steps) override;
    void pointerLeft() override;

private:
    using Clock = std::chrono::steady_clock;
    struct Item {
        Spring x{theme::springSpatial}, present{theme::springFastSpatial, 0.0f}, jump{theme::springFastSpatial, 0.0f};
        std::shared_ptr<const Image> icon;
        bool placed = false, leaving = false;
    };
    struct Shot {
        std::shared_ptr<const Image> image;
        float aspect = 1.6f;
        Clock::time_point asked{};
        int failures = 0;
        bool waiting = false;
    };

    void advance(float seconds) override;
    Scene layout(Renderer& renderer) override;
    DockState gather(Renderer& renderer);
    void laidOut() override;
    bool moving() const override { return more_; }
    bool wanted() const;  // it should be on screen now
    void openPopup(const std::string& key);
    void closePopup();
    void fit();
    void askForPictures();
    float cell() const;
    std::size_t dropPosition() const;

    std::string outputName_;
    DockMode mode_;
    bool more_ = false;  // something has not come to rest
    bool top_;  // at the top edge (the bar is at the bottom)
    Spring shown_{theme::springSpatial, 0.0f};
    bool revealed_ = false, menu_ = false;
    std::optional<Clock::time_point> revealAt_, hideAt_, openAt_, closeAt_;
    std::map<std::string, Item> items_;
    Rect panel_{}, popupRect_{};
    int wide_ = usualWidth;  // as asked for

    // The popup over an app: its name, or its windows.
    std::string popupKey_, wantKey_;
    bool popupOpen_ = false, cards_ = false;
    Spring popup_{theme::springFastSpatial, 0.0f}, popupX_{theme::springSpatial, 0.0f};
    std::map<std::string, Shot> shots_;

    bool closing_ = false;  // the launcher was there when the button went down

    // A press that may become a drag.
    std::string pressKey_, dragKey_;
    float pressX_ = 0;
};
