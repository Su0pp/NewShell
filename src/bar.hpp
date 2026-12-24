#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <array>
#include <memory>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "protocols.hpp"
#include "scene.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;
struct Output;

// The layer-shell surface on one monitor.
class Bar : public PointerTarget {
public:
    Bar(App& app, Output& output);
    ~Bar() override;
    Bar(const Bar&) = delete;
    Bar& operator=(const Bar&) = delete;

    // Draw now, or after the pending frame if one is already on its way.
    void requestRedraw();
    // Like requestRedraw(), when only the visualizer's levels have changed.
    void levelsChanged();

    wl_surface* surface() const { return surface_; }
    // Pointer events, in logical surface coordinates.
    // True if the control under the pointer changed.
    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;  // the left button
    void pointerSecondary() override;           // a right click
    void pointerMiddle() override;              // a middle click
    void pointerScrolled(int steps) override;   // wheel notches, positive downwards
    void pointerLeft() override;
    // Closes the open popup, if any (Escape).
    void dismiss();
    bool overClickable() const override { return isClickable(ui_.hovered()); }
    // True while the player popup is open.
    bool popupOpen() const { return ui_.popupOpen(); }
    // The audio popup is open or opening.
    bool audioOpen() const { return ui_.audioPopup() > 0.01f; }
    bool showsProgress() const { return ui_.mediaOpen() || pillWords_; }
    // True while the player popup shows lyrics whose words light up one by one.
    bool showsWords() const { return pillWords_ || (wordTimed_ && ui_.mediaOpen() && ui_.lyrics() > 0.05f); }
    // Milliseconds until hand-scrolled lyrics glide back (-1 = not scrolled), and the glide.
    int glideWait() const { return ui_.lyricsGlideWait(); }
    void glideTick() {
        if (ui_.lyricsGlideBack()) requestRedraw();
    }

private:
    void draw();
    // The changed parts of the buffer when only the bars moved.
    std::vector<EGLint> meterDamage(const std::vector<Rect>& before, int bufferWidth,
                                    int bufferHeight) const;
    // Where along the progress bar the pointer is, 0 to 1.
    std::optional<float> seekFraction() const;
    // Where along a slider the pointer is, 0 to 1.
    std::optional<float> sliderFraction(const Control& slider) const;
    // Sets the volume whose slider is being dragged to the pointer.
    void dragVolume();
    void activate(const Control& clicked, std::optional<float> seek);
    void updateWindow();
    // Keeps the keyboard and focus grab in step with whether a popup is open.
    void syncPopup();
    // Whether a click here is outside the open popup.
    bool outsidePopup() const;
    static void onGrabCleared(void* data, hyprland_focus_grab_v1* grab);
    void activateTray(const std::string& key);
    void toggleMenu(const std::string& key);
    // Brings the tray icons and the open menu up to date before a frame. Returns
    // the menu to draw, or nullptr.
    const TrayMenu* updateTray();
    void setInputRegion();
    void advanceAnimations();
    void setScale(std::uint32_t scale120);

    static void onConfigure(void* data, zwlr_layer_surface_v1* layerSurface,
                            std::uint32_t serial, std::uint32_t width, std::uint32_t height);
    static void onClosed(void* data, zwlr_layer_surface_v1* layerSurface);
    static void onPreferredBufferScale(void* data, wl_surface* surface, std::int32_t factor);
    static void onFractionalScale(void* data, wp_fractional_scale_v1* object,
                                  std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t time);

    App& app_;
    Output& output_;

    wl_surface* surface_ = nullptr;
    zwlr_layer_surface_v1* layerSurface_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;

    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;

    int width_ = 0;   // logical pixels
    int height_ = 0;  // logical pixels
    std::uint32_t scale120_ = 120;  // scale in 1/120ths, so 150 means 1.25x
    bool dirty_ = false;
    bool wholeFrame_ = true;  // more than the visualizer has changed

    struct Point {
        float x, y;
    };

    Interaction ui_;
    Scene scene_;  // the frame on screen, used for hit testing
    std::optional<Point> pointer_;
    // The tray menu the app has been told is open, and its open submenus.
    std::string shownMenu_;
    // How many rows each lyric line wraps to at its two sizes, worked out once per song.
    std::uint64_t lyricRowsId_ = 0;
    bool lyricRowsRoman_ = false, lyricRowsBig_ = false;
    std::uint64_t coverId_ = ~std::uint64_t{0};
    std::shared_ptr<const Image> blurred_;
    std::optional<CoverTint> tint_;
    std::shared_ptr<const std::vector<LyricRows>> lyricRows_;
    bool wordTimed_ = false;
    bool pillWords_ = false;  // the pill shows a lyric whose words light up
    std::vector<int> shownPath_;
    // A tray item that was just clicked, in case it turns out to have only a
    // menu.
    std::string clickedItem_;
    bool popupShown_ = false;  // a popup was open at the last frame
    std::chrono::steady_clock::time_point grabStart_{};  // when the focus grab was made
    hyprland_focus_grab_v1* grab_ = nullptr;
    // The focused window as last measured, with its icon.
    std::optional<WindowItem> shownWindow_;
    std::shared_ptr<const Image> windowIcon_;
    // The volume popup's app icons, kept until the apps change (looked up again now and then
    // for those without one, as their window may only just have appeared).
    struct AppKey {
        std::uint32_t index;
        std::string name, icon, binary, application;
        int pid;
        bool operator==(const AppKey&) const = default;
    };
    std::vector<AppKey> appKeys_;
    std::map<std::uint32_t, std::shared_ptr<const Image>> appIconCache_;
    std::chrono::steady_clock::time_point appIconsAt_{};
    void updateAppIcons(const AudioState& audio);
    const PowerState* updatePower();
    PowerState powerView_;
    float windowTitleWidth_ = 0;
    bool animating_ = false;
    std::chrono::steady_clock::time_point lastFrame_;
};
