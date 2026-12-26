#pragma once

#include <EGL/egl.h>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "calc.hpp"
#include "desktop.hpp"
#include "hyprland.hpp"
#include "keys.hpp"
#include "resting.hpp"
#include "protocols.hpp"
#include "scene.hpp"
#include "spring.hpp"
#include "target.hpp"
#include "ui.hpp"

class App;

// What the launcher remembers: favourites (in the order they were added), hidden apps and how
// often and when each app was started. A small JSON file in the shell's state folder.
class LauncherPrefs {
public:
    LauncherPrefs();
    bool favorite(const std::string& id) const;
    bool hidden(const std::string& id) const;
    void toggleFavorite(const std::string& id);
    void setHidden(const std::string& id, bool hidden);  // hiding also removes the favourite
    void recordLaunch(const std::string& id);
    // How much an app is used, older use counting for less (halves every thirty days).
    double frecency(const std::string& id) const;
    const std::vector<std::string>& favorites() const { return favorites_; }
    const std::vector<std::string>& hiddenApps() const { return hidden_; }
    // The calculator's recent answers, newest first.
    struct Answer {
        std::string expression, text;
        std::int64_t when = 0;  // milliseconds since the epoch
    };
    const std::vector<Answer>& answers() const { return answers_; }
    void addAnswer(const std::string& expression, const std::string& text);
    void clearAnswers();
    // The emoji and symbols picked on `:emoji`, newest first (without their skin tone).
    const std::vector<std::string>& recentEmoji() const { return emoji_; }
    void recordEmoji(const std::string& text);
    // Colours picked from the screen, newest first, as "#rrggbb".
    const std::vector<std::string>& colours() const { return colours_; }
    void recordColour(const std::string& hex);

    // Reads the file again (after a restore from a backup).
    void reload();

private:
    void read();
    void save() const;

    std::string file_;
    std::vector<std::string> favorites_, hidden_;
    struct Use {
        int count = 0;
        std::int64_t last = 0;  // milliseconds since the epoch
    };
    std::map<std::string, Use> usage_;
    std::vector<Answer> answers_;
    std::vector<std::string> emoji_;
    std::vector<std::string> colours_;
};

// The application launcher: a layer-shell surface in the middle of a monitor with a search bar
// over the installed apps. Type to filter, Up/Down/Tab to move, Enter to start, Escape to leave,
// right-click (or the menu key) for the app menu.
class Launcher : public PointerTarget {
public:
    Launcher(App& app, wl_output* output, std::string outputName, std::string startQuery = "");
    ~Launcher() override;
    Launcher(const Launcher&) = delete;
    Launcher& operator=(const Launcher&) = delete;

    wl_surface* surface() const { return surface_; }
    const std::string& outputName() const { return outputName_; }

    void requestRedraw();
    const std::string& query() const { return query_; }
    // Shows another search (":clip" and the like), typed as if by hand.
    void show(const std::string& query) { setQuery(query + " "); requestRedraw(); }
    // The clipboard history changed: refresh the list when it is the one on screen.
    void clipboardChanged();
    // The favourites and hidden apps were changed on disk (a backup was restored).
    void reloadPrefs() {
        prefs_.reload();
        if (open_) changed();
    }
    void placesChanged();  // places looked up for `:location` came in
    void calendarsChanged();  // for `:event` and `:calendars`
    void wordsChanged();
    void filesChanged();
    // Fades away. Whoever owns the launcher deletes it once finished() is true.
    void close();
    // Escape: the menu first, then the launcher.
    void dismiss();
    void typed(const KeyPress& press);
    bool isOpen() const { return open_; }
    // The cursor blinks: milliseconds until it turns over (-1 while closed), and the redraw then.
    int blinkWait() const;
    void blinkTick();
    bool finished() const { return !open_ && slide_.value() <= 0.002f && drawn_; }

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
    // One row as the launcher knows it: what it looks like and what Enter does.
    struct Row {
        LauncherRow view;
        enum class Do { None, App, Copy, Window, Action, Web, Fill, Clip, Setting, ClearAnswers, Location, Backup, Emoji, Pick, EventAdd, EventRemove, CalendarAdd, CalendarRemove, File } what = Do::None;
        int app = -1;      // an index into apps_
        std::size_t clip = 0;      // an index into the clipboard history
        std::size_t clipHash = 0;  // tells an entry apart after the history changed
        std::string expression;  // the calculator row: what was asked, for the history
        std::string text;  // text to copy, a window's address, an action's key, a query or a search
    };
    struct Action {
        std::string key, title, words, glyph;
        bool asks = false;
    };

    void draw();
    void advanceAnimations();
    LauncherState gather();
    void rebuild();
    void rank(const std::string& query);
    // The files found for the text, as many as `limit`, under a heading.
    void fileRows(const std::string& text, std::size_t limit);
    int score(const DesktopApp& app, const std::string& query) const;
    std::vector<Action> actions() const;
    void runAction(const std::string& key);
    void select(int index);
    void scrollToSelection();
    float maxScroll() const;
    void launch(int index);
    // A button, or an arrow key, on a row of `:settings`: "minus", "plus", "toggle" or "reset".
    void changeSetting(int index, const std::string& what, int times = 1);
    bool onSettingsPage() const;
    // Typing a number into a setting: click its value (or Enter) to begin, Enter to apply, Escape to drop it.
    void beginEdit(int index);
    void commitEdit();
    void cancelEdit() { editRow_ = -1; }
    bool typeIntoEdit(const KeyPress& press);
    void openChoices(int index, float x, float y);
    void activate(const Control& clicked);
    void openMenu(int index, float x, float y);
    void closeMenu() { menuRow_ = -1; }
    void menuAct(const std::string& id);
    void removeClip(int row);
    void copyClip(const Row& row);
    std::optional<LauncherPreview> previewOf(const Row& row);
    void setQuery(std::string query);
    void changed();
    std::shared_ptr<const Image> iconOf(int app);
    bool outsidePanel() const;
    void setInputRegion();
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
    bool drawn_ = false;
    bool open_ = true;
    std::chrono::steady_clock::time_point lastFrame_;

    Interaction ui_;
    Scene scene_;
    std::optional<Point> pointer_;
    // Whether its place is known, and whether it points at what is there: a mouse that has only rested since the
    // launcher opened does not, and typing puts it aside too.
    bool placed_ = false, aimed_ = false;
    RestingMouse resting_{app_, outputName_, static_cast<int>(launcherPanelWidth + 2 * launcherMargin),
                          static_cast<int>(launcherPanelHeight + 2 * launcherMargin)};
    std::optional<Point> rest_;  // where it was last, by the compositor's own account
    std::chrono::steady_clock::time_point asked_{};
    Control aim() const;
    std::chrono::steady_clock::time_point opened_ = std::chrono::steady_clock::now();
    Spring slide_{theme::springSpatial};
    Spring scroll_{theme::springSpatial};

    LauncherPrefs prefs_;
    std::vector<DesktopApp> apps_;
    std::map<int, std::shared_ptr<const Image>> icons_;  // an app's icon; nullptr = none found
    std::string query_;
    std::size_t anchor_ = 0;  // the other end of the selection; equal to caret_ when nothing is selected
    std::chrono::steady_clock::time_point typedAt_ = std::chrono::steady_clock::now();  // the cursor shows solid after a key
    bool blinkShown_ = true;
    std::size_t caret_ = 0;  // where typing goes: a byte offset into query_, on a character boundary
    std::vector<Row> rows_;
    std::string footer_, empty_;
    int selected_ = 0;
    int menuRow_ = -1;  // the row the menu is open for
    int editRow_ = -1;  // the settings row whose number is being typed
    std::string editText_;
    bool editFresh_ = false;  // nothing typed yet: the first key replaces the number
    Point menuAt_{0, 0};
    std::map<std::string, std::pair<int, int>> imageSizes_;  // a copied picture's real size
    std::string confirm_;  // an action that waits for a second Enter
    std::string calendarMessage_;  // what adding or removing on the calendar pages came to
    std::string backupMessage_;  // what the last save or restore on the :backup page said
    std::chrono::steady_clock::time_point confirmAt_{};
};
