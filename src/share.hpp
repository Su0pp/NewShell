#pragma once

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "capture.hpp"
#include "keys.hpp"
#include "shell_window.hpp"
#include "resting.hpp"
#include "spring.hpp"
#include "wm.hpp"

// The question which window, screen, workspace or area an app gets to see, asked by the desktop portal.
//
// xdg-desktop-portal-hyprland starts a program for that (screencopy:custom_picker_binary) and reads the answer from
// its output; xdg-desktop-portal-wlr does the same with a command. That program is NewShell itself, under the name
// newshell-share-picker: it hands the question to the running shell over a socket and prints what comes back.
namespace share {

// What the portal offers.
struct Request {
    struct Window {
        std::string id, appId, title;
        std::string address;  // the compositor's, "" when the portal does not say
    };
    struct Workspace {
        std::string id;  // as the answer names it: "workspace-id:3" or "workspace:web"
        std::string name;
        std::string output;
    };
    std::vector<Window> windows;
    std::vector<std::string> screens;  // empty: every monitor there is
    std::vector<Workspace> workspaces;
    bool wlr = false;     // for xdg-desktop-portal-wlr: whole screens only
    bool remember = false;  // "without asking again" starts switched on
};
Request parse(const std::string& json);

// Whether this process was started as the picker, and what it then does.
bool isPicker(int argc, char** argv);
int run(int argc, char** argv);

// The shell's end of the socket. One question at a time; a second one is declined.
class Server {
public:
    Server();
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    int fd() const { return listener_; }
    int clientFd() const { return client_; }
    // Call when either is readable. A question, once it is complete.
    std::optional<Request> process();
    bool waiting() const { return client_ >= 0; }
    // "" declines.
    void answer(const std::string& text);

private:
    void drop();
    std::string path_, read_;
    int listener_ = -1, client_ = -1;
    bool asked_ = false;
};

}  // namespace share

// The dialog. Whoever owns it takes answer() once it is there and deletes it when finished() is true.
class SharePicker : public ShellWindow {
public:
    // `screens` are pictures of the monitors, taken before anything of the dialog was on them.
    SharePicker(App& app, wl_output* output, std::string outputName, share::Request request,
                std::map<std::string, std::shared_ptr<const Image>> screens);

    const std::string& outputName() const { return outputName_; }
    bool isOpen() const { return open_; }
    void close();
    bool finished() const { return gone() || (!open_ && present_.value() < 0.01f); }
    std::optional<std::string> takeAnswer() { return std::exchange(answer_, std::nullopt); }
    // The button that starts drawing an area was used; the areas' overlays are the owner's to make.
    bool takeWantsArea() { return std::exchange(wantsArea_, false); }
    // Steps aside while an area is drawn, and comes back.
    void hide(bool hidden);
    // An area was drawn, relative to the monitor.
    void area(const std::string& monitor, int x, int y, int width, int height);

    void typed(const KeyPress& press);
    void escape() { decline(); }
    void capturesArrived(const std::vector<WindowCapture::Result>& results);
    int timeout() const;
    void tick();

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerScrolled(int steps) override;

private:
    using Clock = std::chrono::steady_clock;
    enum class Tab { Windows, Screens, Workspaces, Area };
    struct Shot {
        std::shared_ptr<const Image> image;
        float aspect = 1.6f;
        bool waiting = false;
        int failures = 0;
        Clock::time_point asked{};
    };

    void advance(float seconds) override {
        present_.step(seconds);
        scroll_.step(seconds);
    }
    bool moving() const override { return !present_.resting() || !scroll_.resting(); }
    Scene layout(Renderer& renderer) override;
    bool blank() const override { return hidden_; }
    int count() const;
    int columns() const;
    void show(Tab tab);
    void choose(int item);
    void share();
    void decline();
    void askForPictures();
    float maxScroll() const;
    void reveal();

    std::string outputName_;
    RestingMouse resting_;
    share::Request request_;
    std::map<std::string, std::shared_ptr<const Image>> screens_;
    std::map<std::string, std::shared_ptr<const Image>> icons_;  // by window id
    std::map<std::string, Shot> shots_;                          // by address
    std::set<std::string> seen_;                                 // the windows in view
    std::vector<WindowManager::Client> clients_;
    std::vector<WindowManager::Screen> geometry_;
    std::vector<Tab> tabs_;
    Tab tab_ = Tab::Windows;
    int selected_ = -1;
    bool remember_, open_ = true, hidden_ = false, wantsArea_ = false;
    std::optional<std::string> answer_;
    Spring present_{theme::springFastSpatial, 0.0f};
    Spring scroll_{theme::springSpatial, 0.0f};
    float contentHeight_ = 0, tileHeight_ = 0;
    Rect grid_{};
    Clock::time_point lastClick_{};
};

// Drawing an area on one monitor. There is one on each, so that it can be drawn anywhere.
class ShareArea : public ShellWindow {
public:
    ShareArea(App& app, wl_output* output, std::string outputName);
    const std::string& outputName() const { return outputName_; }
    bool pointed() const { return pointer_.has_value(); }
    struct Result {
        int x, y, width, height;
    };
    std::optional<Result> takeResult() { return std::exchange(result_, std::nullopt); }
    bool takeCancelled() { return std::exchange(cancelled_, false); }
    void typed(const KeyPress& press);
    // One is being drawn: those on the other monitors go.
    bool drawing() const { return drawing_; }
    void clear() {
        if (area_.width <= 0) return;
        area_ = {};
        requestRedraw();
    }

    bool pointerMoved(float x, float y) override;
    void pointerButton(bool pressed) override;
    void pointerSecondary() override { cancelled_ = true; }

private:
    Scene layout(Renderer& renderer) override;
    bool usable() const { return area_.width >= 16 && area_.height >= 16; }
    void accept();

    std::string outputName_;
    Rect area_{};
    Point from_{0, 0};
    bool drawing_ = false, cancelled_ = false;
    std::optional<Result> result_;
};
