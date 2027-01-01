#pragma once

#include <array>
#include <chrono>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "../backdrop.hpp"
#include "../clock.hpp"
#include "../host.hpp"
#include "../scene.hpp"
#include "../spring.hpp"
#include "accounts.hpp"
#include "greetd.hpp"
#include "look.hpp"

// The login screen, for greetd (https://git.sr.ht/~kennylevinsen/greetd): a program of its own. greetd starts a
// compositor as a user of its own, that starts this, and this asks greetd over a socket to check the password and to
// start a session. It has nothing of the shell but how windows are made and drawn, so that it needs few libraries and
// works also when the shell does not.
class Greeter : public Host {
public:
    // `preview` shows it inside a session: nothing is checked and nothing starts.
    Greeter(greeter::Look look, bool preview);
    ~Greeter() override;

    // Until a session is on its way, or the preview is left.
    void run();

    PointerTarget* targetFor(const wl_surface* surface) const override;
    void typed(const KeyPress& press) override;
    // Escape.
    void dismissPopups() override;

private:
    class Surface;
    friend class Surface;
    enum class Sent { Login, Start, Cancel };
    enum class Step { Idle, Checking, Asked, Starting, Cancelling };
    enum class Open { None, Sessions, Accounts };

    Monitor& newMonitor() override { return *monitors_.emplace_back(std::make_unique<Monitor>()); }
    void monitorCame(Monitor& monitor) override;
    void monitorGone(std::uint32_t globalName) override;
    void modifiersChanged() override { redraw(); }

    // What it waits for: the compositor, the clock, greetd and the wallpaper, and nothing else.
    void watch();
    void redraw();
    void process();
    int timeout() const;
    void tick();

    void submit();
    void begin();
    void answer(const std::string* text);
    void start();
    void cancel();
    void wrong(const std::string& why);
    void wipe();
    void activate(const Control& control);
    void choose(int item);
    void chooseAccount(int index);
    void scrolled(int steps);
    void awake();
    void screens(bool on);
    void stepShake(std::chrono::steady_clock::time_point now);
    GreeterState state() const;
    std::vector<std::string> items() const;
    void remember() const;
    void recall();
    void reply(const std::string& json);
    void send(Sent what, const std::string& json);

    bool preview_;
    bool ready_ = false;  // the monitors of the start are known by name
    std::vector<std::unique_ptr<Monitor>> monitors_;
    Backdrops backdrops_;
    Clock clock_;
    greeter::Connection connection_;
    std::vector<greeter::Account> accounts_;
    std::vector<greeter::Session> sessions_;
    std::map<std::string, std::string> lastSession_;  // login -> session
    greeter::Look look_;
    std::vector<std::unique_ptr<Surface>> surfaces_;

    int account_ = 0;  // accounts_.size(): somebody else, whose name is typed
    int session_ = 0;
    std::string other_;  // that name, once it is typed
    std::string typed_;
    std::deque<Sent> sent_;  // what greetd has still to answer, in its order
    bool pending_ = false;  // typed_ is the password for the first question
    Step step_ = Step::Idle;
    bool again_ = false;    // log in as soon as the old try is called off
    std::string question_;  // what PAM asks beyond the password
    bool visible_ = false;
    std::string note_;
    bool bad_ = false;
    bool done_ = false;
    bool started_ = false;  // a session: the compositor has to go for it

    Open open_ = Open::None;
    int cursor_ = 0, first_ = 0;
    std::string armed_;
    std::chrono::steady_clock::time_point armedAt_{};
    Spring shake_{theme::springSpatial};
    std::chrono::steady_clock::time_point shakeAt_{};
    std::optional<std::chrono::steady_clock::time_point> pretend_;  // when the preview answers

    std::chrono::steady_clock::time_point used_ = std::chrono::steady_clock::now();
    bool dark_ = false;
    std::map<wl_output*, zwlr_output_power_v1*> power_;
};
