#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "capture.hpp"
#include "hyprland.hpp"
#include "keys.hpp"
#include "shell_window.hpp"
#include "scene.hpp"
#include "spring.hpp"

class App;

// The overview: a full-screen layer over a blurred picture of the desktop, with the workspaces
// along the top and a live preview of each window below. Click a window to go to it, drag it onto
// a workspace to move it, close it with the cross, Delete, Ctrl+W or a middle click; type to search.
class Overview : public ShellWindow {
public:
    Overview(App& app, wl_output* output, std::string outputName, std::shared_ptr<const Image> backdrop);
    ~Overview() override;

    const std::string& outputName() const { return outputName_; }

    // Fades away. Whoever owns the overview deletes it once finished() is true.
    void close();
    // Escape: a search first, then the overview.
    void dismiss();
    void typed(const KeyPress& press);
    // Another press of the key that opened it: on to the next window.
    void cycle();
    bool isOpen() const { return open_; }
    bool finished() const { return !open_ && present_.value() <= 0.002f && drawn_ && !focusPending(); }

    // Work that is due: the next preview, the next look at the compositor. Milliseconds, or -1.
    int timeout() const;
    void tick();
    // Pictures of windows have arrived.
    void capturesArrived(std::vector<WindowCapture::Result> results);

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerMiddle() override;
    void pointerScrolled(int steps) override;
    void pointerLeft() override;

private:
    using Clock = std::chrono::steady_clock;

    struct Win {
        WindowManager::Client client;
        std::shared_ptr<const Image> shot;
        std::shared_ptr<const Image> icon;
        bool iconLooked = false;
        float aspect = 1.6f;
        int failures = 0;
        bool everAsked = false;
        Clock::time_point shotAt{};
        Clock::time_point closingUntil{};  // asked to close: hidden until then
        bool gone = false;                 // no longer on the compositor's list
        bool placed = false;
        Spring present{theme::springSpatial};
        Spring selected{theme::springFastSpatial};
        Spring x{theme::springSpatial}, y{theme::springSpatial};
    };

    bool focusPending() const { return !pendingFocus_.empty(); }
    // The windows that pass the search, the monitor filter and the workspace, in the order shown.
    std::vector<std::string> visible() const;
    bool hiddenNow(const Win& win) const;
    // The workspaces the strip shows: those with windows, and each monitor's current one.
    std::vector<WindowManager::Space> shownSpaces() const;
    int windowsOn(const std::string& workspace) const;
    void refresh();
    void applyList(std::vector<WindowManager::Client> clients);
    void select(const std::string& address, bool reveal = true);
    // After the list changed: keeps the selected window, or the one that took its place.
    void fixSelection();
    void move(int by);
    void moveRow(int rows);
    void pickSpace(int index);
    void toggleMonitorOnly();
    void startingSelection();
    void activateWindow(const std::string& address);
    void closeWindow(const std::string& address);
    void moveWindow(const std::string& address, int tile);
    void activate(const Control& clicked);
    void scheduleRefresh(std::chrono::milliseconds in);
    void askForPictures();
    int pictureEdge() const;
    OverviewGrid grid() const;

    void advance(float seconds) override;
    bool moving() const override;
    Scene layout(Renderer& renderer) override;
    void laidOut() override;
    void closed() override;
    std::optional<Control> under() const override;
    void underlay(Renderer& renderer) override;
    void clickedElsewhere() override;
    bool onPanel() const override { return pointer_.has_value(); }
    OverviewState gather();

    std::string outputName_;
    std::shared_ptr<const Image> backdrop_;

    bool grabTried_ = false;

    bool open_ = true;

    Spring present_{theme::springEffects};
    Spring scroll_{theme::springSpatial};
    float scrollTarget_ = 0;
    bool reveal_ = false;

    std::map<std::string, Win> wins_;
    std::vector<std::string> order_;  // by how recently they had the focus
    std::vector<WindowManager::Space> spaces_;
    std::vector<WindowManager::Screen> screens_;
    std::string selected_;
    int spaceIndex_ = 0;  // 0 all, n: the n-th workspace of the strip
    std::string query_;
    std::size_t caret_ = 0;   // where typing goes: a byte offset into query_, on a character boundary
    std::size_t anchor_ = 0;  // the other end of the selection; equal to caret_ when nothing is selected
    bool monitorOnly_ = false;
    int lastIndex_ = 0;   // where the selected window was in the list, for when it goes
    bool loaded_ = false; // the first list has been read: windows after it fade in
    int quick_ = 0;       // looks at the compositor still to make soon after a change

    // Dragging a window.
    bool pressed_ = false;
    bool pressedOnBackground_ = false;
    Point pressAt_{0, 0};
    std::string pressedCard_;
    bool dragging_ = false;
    std::string dragged_;
    Point dragAt_{0, 0};
    int dropIndex_ = -1;
    Spring drop_{theme::springFastSpatial};

    Clock::time_point nextRefresh_;
    Clock::time_point lastAsk_{};
    std::string pendingFocus_;
    Clock::time_point focusAt_{};
    bool live_ = true;
};
