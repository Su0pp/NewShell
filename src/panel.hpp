#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <map>
#include <string>
#include <utility>

#include "keys.hpp"
#include "shell_window.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "system.hpp"

class App;

// The control centre: a layer-shell surface of its own that slides in from the
// right edge, beside the bar. It lives from the click on the bar's hub button
// until its slide out has finished.
class Panel : public ShellWindow {
public:
    Panel(App& app, wl_output* output, std::string outputName);
    ~Panel() override;

    const std::string& outputName() const { return outputName_; }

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
    void pointerScrolled(int steps) override;
    void pointerLeft() override;

private:
    void advance(float seconds) override;
    bool moving() const override;
    Scene layout(Renderer& renderer) override;
    void laidOut() override;
    void closed() override;
    void clickedElsewhere() override;
    HubState gather();
    void activate(const Control& clicked, std::optional<float> seek);
    std::optional<float> sliderFraction(const Control& slider) const;
    void dragSlider();
    void setBrightness(float value);
    enum class Page { Main, Bluetooth, Wifi, Phone };
    void showPage(Page page);
    void closePrompt();
    void syncWifi();
    WifiPrompt promptView();
    NotesView gatherNotes();
    void closePower();

    std::string outputName_;

    bool grabTried_ = false;

    bool open_ = true;
    std::chrono::steady_clock::time_point closedAt_{};
    bool closedByClick_ = false;

    Spring slide_{theme::springSpatial};
    Spring page_{theme::springSpatial};
    Spring power_{theme::springFastSpatial};
    std::array<Spring, 6> tiles_{Spring{theme::springEffects}, Spring{theme::springEffects},
                                 Spring{theme::springEffects}, Spring{theme::springEffects},
                                 Spring{theme::springEffects}, Spring{theme::springEffects}};
    bool onBluetoothPage_ = false;
    bool onWifiPage_ = false;
    bool onPhonePage_ = false;
    bool subpageIsPhone_ = false;
    std::string phoneAsked_;  // unpairing takes a second click
    void phoneAction(const std::string& id);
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

    // The tint and blurred background, worked out once per cover.
    std::uint64_t coverId_ = 0;
    std::optional<CoverTint> tint_;
    std::shared_ptr<const Image> blurred_;
    std::string btTyped_;  // a pairing code being typed
    std::string btAsked_;  // the device it is for
    void answerBluetooth(bool accept);
};
