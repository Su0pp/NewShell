#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "displays.hpp"
#include "keys.hpp"
#include "protocols.hpp"
#include "settings_page.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// The settings window: an ordinary window (class "newshell-settings") with a page per part of the
// shell, a search over all of them, and the monitors' setup.
class SettingsWindow : public PointerTarget {
public:
    SettingsWindow(App& app, int page = 0);
    ~SettingsWindow() override;
    SettingsWindow(const SettingsWindow&) = delete;
    SettingsWindow& operator=(const SettingsWindow&) = delete;

    static constexpr const char* appId = "newshell-settings";

    wl_surface* surface() const { return surface_; }
    bool closed() const { return closed_; }
    void close() { closed_ = true; }
    void requestRedraw();
    // The monitors, or a setting changed somewhere else.
    void refresh();
    void typed(const KeyPress& press);
    // Escape: the menu, then a number being typed, then the search. It does not close the window.
    void dismiss();
    void keyboard(bool here);
    int blinkWait() const;
    void blinkTick();

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override {}
    void pointerMiddle() override {}
    void pointerScrolled(int steps) override;
    void pointerLeft() override;
    bool overClickable() const override;

private:
    struct Option {
        std::string text;
        double value = 0;           // of a setting, a scale or a rotation
        int width = 0, height = 0;  // of a resolution
        int refresh = 0;
    };

    void draw();
    void build();
    void show(int page);
    void act(const Control& clicked);
    void changed(const std::string& key);
    void openMenu(const std::string& key);
    void closeMenu() { menuKey_.clear(); options_.clear(); }
    void choose(int option);
    void beginEdit(const std::string& key);
    void commitEdit();
    void slide();
    bool textShown() const { return searchChosen_ || !search_.empty() || !editing_.empty(); }
    bool caretShown() const;
    float maxScroll() const;
    bool blocked() const;  // the question about a new setup is up

    // The monitors' setup being put together.
    Displays::Setup* chosen();
    void syncPlan();
    bool planChanged() const;
    void resized(const Displays::Setup& before, Displays::Setup& after);

    void setScale(std::uint32_t scale120);
    static void onFrame(void* data, wl_callback* callback, std::uint32_t);

    App& app_;
    wl_surface* surface_ = nullptr;
    xdg_surface* shellSurface_ = nullptr;
    xdg_toplevel* toplevel_ = nullptr;
    wp_viewport* viewport_ = nullptr;
    wp_fractional_scale_v1* fractionalScale_ = nullptr;
    wl_callback* frame_ = nullptr;
    wl_egl_window* window_ = nullptr;
    EGLSurface eglSurface_ = EGL_NO_SURFACE;
    int width_ = 1040, height_ = 760;
    int nextWidth_ = 0, nextHeight_ = 0;
    std::uint32_t scale120_ = 120;
    bool configured_ = false, dirty_ = false, animating_ = false, closed_ = false;
    std::chrono::steady_clock::time_point lastFrame_;

    Interaction ui_;
    SettingsScene scene_;
    std::optional<std::pair<float, float>> pointer_;
    bool held_ = false;
    bool swallow_ = false;  // this click only closed a menu

    int page_ = 0;
    std::string search_;
    bool searchChosen_ = false;  // the field was clicked
    std::vector<SettingsItem> items_;
    bool stale_ = true;       // items_ has to be made again
    float builtFor_ = 0;      // the row width it was measured for
    Spring scroll_{theme::springSpatial};
    bool keyboard_ = false;
    std::chrono::steady_clock::time_point typedAt_ = std::chrono::steady_clock::now();
    bool blinkShown_ = true;

    std::string editing_, editText_;
    bool editFresh_ = false;
    std::string sliding_;
    std::string menuKey_;
    std::vector<Option> options_;
    int menuCurrent_ = -1;
    float menuScroll_ = 0;

    std::vector<Displays::Setup> plan_, planBase_;  // as it is being changed, and as it was read
    std::string selected_;
    std::string moving_;
    std::pair<float, float> moveFrom_{0, 0};
    float moveX_ = 0, moveY_ = 0;
    unsigned displaysSeen_ = ~0u;
};
