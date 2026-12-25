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

#include "keys.hpp"
#include "layer.hpp"
#include "protocols.hpp"
#include "spring.hpp"
#include "target.hpp"

// The login screen, for greetd (https://git.sr.ht/~kennylevinsen/greetd). greetd starts a compositor as a user of
// its own, that starts `NewShell greeter`, and this asks greetd over a socket to check the password and to start a
// session. The shell itself does not run then: App::greet() has a small loop of its own.
namespace greeter {

struct Account {
    std::string login, name;
};
struct Session {
    std::string id;       // the entry's file name without its ending
    std::string name;
    std::string command;  // for a shell
    std::vector<std::string> desktops;
};
// The people who can log in here, and what can be started for them (Wayland sessions).
std::vector<Account> accounts();
std::vector<Session> sessions();

// Where the shell puts how the login screen looks, and where that keeps who logged in last.
std::string folder();

// What the shell writes there: the colours, and a copy of each monitor's wallpaper ("" for the others).
struct Look {
    std::vector<float> colours;
    std::map<std::string, std::string> wallpapers;
};
Look readLook();
// Copies what changed. Does nothing when the login screen has not been set up. Slow for a big picture.
void writeLook(const Look& look);
bool wantsLook();

// The socket. Messages are a length and JSON; one is answered before the next is sent.
class Connection {
public:
    ~Connection();
    // False when it cannot be reached.
    bool open(const std::string& path);
    int fd() const { return fd_; }
    bool send(const std::string& json);
    // What has come, whole messages only. Nothing left to come: closed() is true.
    std::vector<std::string> receive();
    bool closed() const { return fd_ < 0; }

private:
    int fd_ = -1;
    std::string read_;
};

// `NewShell greeter setup` and the like; see greeter_setup.cpp.
bool isCommand(int argc, char** argv);
int run(int argc, char** argv);

}  // namespace greeter

class Greeter {
public:
    // `preview` shows it inside a session: nothing is checked and nothing starts.
    Greeter(App& app, bool preview);
    ~Greeter();
    Greeter(const Greeter&) = delete;
    Greeter& operator=(const Greeter&) = delete;

    PointerTarget* targetFor(const wl_surface* surface) const;
    void addOutput(wl_output* output, const std::string& name);
    void removeOutput(wl_output* output);
    void typed(const KeyPress& press);
    void escape();
    void redraw();

    int fd() const { return connection_.fd(); }
    void process();
    int timeout() const;
    void tick();
    // A session is on its way, or the preview was left.
    bool done() const { return done_; }
    // Whether the compositor has to go for the session to start.
    bool started() const { return started_; }

private:
    class Surface;
    friend class Surface;
    enum class Sent { Login, Start, Cancel };
    enum class Step { Idle, Checking, Asked, Starting, Cancelling };
    enum class Open { None, Sessions, Accounts };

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

    App& app_;
    bool preview_;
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
    bool done_ = false, started_ = false;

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
