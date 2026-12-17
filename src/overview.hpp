#pragma once

#include <EGL/egl.h>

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
#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The overview: a full-screen layer over a blurred picture of the desktop, with the workspaces
// along the top and a live preview of each window below. Click a window to go to it, drag it onto
// a workspace to move it, close it with the cross, Delete, Ctrl+W or a middle click; type to search.
class Overview : public PointerTarget {
public:
    Overview(App& app, wl_output* output, std::string outputName, std::shared_ptr<const Image> backdrop);
    ~Overview() override;
    Overview(const Overview&) = delete;
    Overview& operator=(const Overview&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }

    void requestRedraw();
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
    void pointerSecondary() override {}
    void pointerMiddle() override;
    void pointerScrolled(int steps) override;
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    using Clock = std::chrono::steady_clock;

    struct Point {
        float x, y;
    };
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

    void draw();
    void advanceAnimations();
    OverviewState gather();
    void syncGrab();
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1* layerSurface);
    static void onPreferredBufferScale(void* data, wl_surface* surface, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1* object, std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t time);
    static void onGrabCleared(void* data, hyprland_focus_grab_v1* grab);

    App& app_;
    std::string outputName_;
    std::shared_ptr<const Image> backdrop_;

    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    hyprland_focus_grab_v1* grab_ = nullptr;
    Clock::time_point grabStart_{};
    bool grabTried_ = false;

    int width_ = 0;
    int height_ = 0;
    std::uint32_t scale120_ = 120;
    bool dirty_ = false;
    bool animating_ = false;
    bool drawn_ = false;
    bool open_ = true;
    Clock::time_point lastFrame_;

    Interaction ui_;
    Scene scene_;
    std::optional<Point> pointer_;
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
