#pragma once

#include <chrono>
#include <array>
#include <memory>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "shell_window.hpp"
#include "scene.hpp"

class App;
struct Output;

// The layer-shell surface on one monitor.
class Bar : public ShellWindow {
public:
    Bar(App& app, Output& output);

    void requestRedraw() override;
    // Like requestRedraw(), when only the visualizer's levels have changed.
    void levelsChanged();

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
    void resized(int width, int height) override;
    void scaleChanged() override;
    void closed() override;
    Scene layout(Renderer& renderer) override;
    void laidOut() override;
    void clickedElsewhere() override;
    // The changed parts of the buffer when only the visualizer's bars moved.
    std::vector<EGLint> damage() override;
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
    void activateTray(const std::string& key);
    void toggleMenu(const std::string& key);
    // Brings the tray icons and the open menu up to date before a frame. Returns
    // the menu to draw, or nullptr.
    const TrayMenu* updateTray();

    Output& output_;

    bool wholeFrame_ = true;  // more than the visualizer has changed
    std::vector<Rect> metersBefore_;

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
};
