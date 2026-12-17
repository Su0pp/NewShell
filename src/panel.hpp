#pragma once

#include <EGL/egl.h>

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <map>
#include <string>
#include <utility>

#include "keys.hpp"
#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "system.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The control centre: a layer-shell surface of its own that slides in from the
// right edge, beside the bar. It lives from the click on the bar's hub button
// until its slide out has finished.
class Panel : public PointerTarget {
public:
    Panel(App& app, wl_output* output, std::string outputName);
    ~Panel() override;
    Panel(const Panel&) = delete;
    Panel& operator=(const Panel&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }

    void requestRedraw();
    // Slides out. Whoever owns the panel deletes it once finished() is true.
    void close();
    void reopen();
    // Escape: the power menu first, then a password being typed, then the panel.
    void dismiss();
    // A key meant for the password field.
    void typed(const KeyPress& press);
    bool isOpen() const { return open_; }
    bool finished() const { return !open_ && slide_.value() <= 0.002f && drawn_; }
    // True shortly after a click beside the panel closed it; the same click
    // may be on the hub button, which must not open it again.
    bool closedByClickRecently() const;
    // True while the player card shows a moving progress bar.
    bool showsProgress() const;

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    void pointerMiddle() override {}
    void pointerScrolled(int steps) override;
    void pointerLeft() override;
    bool overClickable() const override { return isClickable(ui_.hovered()); }

private:
    struct Point {
        float x, y;
    };

    void draw();
    void advanceAnimations();
    HubState gather();
    void activate(const Control& clicked, std::optional<float> seek);
    std::optional<float> sliderFraction(const Control& slider) const;
    void dragSlider();
    void setBrightness(float value);
    void flushBrightness();
    enum class Page { Main, Bluetooth, Wifi };
    void showPage(Page page);
    void closePrompt();
    void syncWifi();
    WifiPrompt promptView();
    NotesView gatherNotes();
    void closePower();
    bool outsidePanel() const;
    void setInputRegion();
    void syncGrab();
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface, std::uint32_t serial,
                            std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1* layerSurface);
    static void onPreferredBufferScale(void* data, wl_surface* surface, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1* object,
                                  std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t time);
    static void onGrabCleared(void* data, hyprland_focus_grab_v1* grab);

    App& app_;
    std::string outputName_;

    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    hyprland_focus_grab_v1* grab_ = nullptr;
    std::chrono::steady_clock::time_point grabStart_{};
    bool grabTried_ = false;

    int width_ = 0;
    int height_ = 0;
    std::uint32_t scale120_ = 120;
    bool dirty_ = false;
    bool animating_ = false;
    bool drawn_ = false;  // at least one frame has been shown
    bool open_ = true;
    std::chrono::steady_clock::time_point lastFrame_;
    std::chrono::steady_clock::time_point closedAt_{};
    bool closedByClick_ = false;

    Interaction ui_;
    Scene scene_;
    std::optional<Point> pointer_;
    Spring slide_{theme::springSpatial};
    Spring page_{theme::springSpatial};
    Spring power_{theme::springFastSpatial};
    std::array<Spring, 6> tiles_{Spring{theme::springEffects}, Spring{theme::springEffects},
                                 Spring{theme::springEffects}, Spring{theme::springEffects},
                                 Spring{theme::springEffects}, Spring{theme::springEffects}};
    bool onBluetoothPage_ = false;
    bool onWifiPage_ = false;
    bool subpageIsWifi_ = false;  // which page the sliding one is, also on its way out
    int wifiScroll_ = 0;
    struct Prompt {
        bool open = false;
        std::string ssid;
        std::string text;
        std::size_t caret = 0;  // a byte offset, always between characters
        bool revealed = false;
    } prompt_;
    bool powerOpen_ = false;
    int bluetoothScroll_ = 0;
    // Each notification as drawn, with the service revision it was made at.
    std::map<std::uint32_t, std::pair<std::uint64_t, NotificationView>> noteViews_;
    bool showHistory_ = false;
    bool showSilenced_ = false;
    int notesScroll_ = 0;
    std::map<std::string, bool> groupFolded_;  // what the user chose for an app's group
    std::set<std::string> foldedNow_;          // what the list showed last, for a click to flip

    std::string user_;
    std::string uptime_;
    std::chrono::steady_clock::time_point uptimeRead_{};
    sys::Backlight backlight_;
    float brightness_ = 0;
    bool brightnessPending_ = false;
    int brightnessSent_ = -1;  // percent last given to the program
    std::chrono::steady_clock::time_point brightnessWritten_{};

    // The tint and blurred background, worked out once per cover.
    std::uint64_t coverId_ = 0;
    std::optional<CoverTint> tint_;
    std::shared_ptr<const Image> blurred_;
    std::string btTyped_;  // a pairing code being typed
    std::string btAsked_;  // the device it is for
    void answerBluetooth(bool accept);
};
