#pragma once

#include <sys/types.h>
#include <systemd/sd-bus.h>

#include <deque>
#include <memory>
#include <string>
#include <vector>

// The session's polkit authentication agent: when a program needs administrator rights, polkit
// asks the agent to have the user prove who they are. The agent only shows the question and
// passes the password on; checking it is done by polkit's own helper, which runs as root.
class Polkit {
public:
    struct User {
        uid_t uid;
        std::string name;
    };
    struct Request {
        std::string action, message, icon, command, cookie;
        std::vector<User> users;  // who may answer
        std::size_t user = 0;     // who does
        enum class State {
            Starting,  // the helper has not asked for anything yet
            Asking,    // it waits for an answer
            Checking,  // it has one
            Stopped,   // it could not run, or gave up without asking: Enter starts it again
        } state = State::Starting;
        std::string prompt;   // what it asks for ("Password: ")
        bool visible = false;  // the answer may be shown as it is typed
        std::string info;     // the latest word from PAM ("Place your finger on the reader")
        std::string error;
        int failures = 0;
        sd_bus_message* call = nullptr;  // answered when it is over
    };

    // nullptr without a system bus or a login session.
    static std::unique_ptr<Polkit> connect();
    ~Polkit();
    Polkit(const Polkit&) = delete;
    Polkit& operator=(const Polkit&) = delete;

    int fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }
    short events() const { return static_cast<short>(bus_ ? sd_bus_get_events(bus_) : 0); }
    int timeout() const;
    int helperFd() const { return helperOut_; }
    // Both return true when something about the request changed.
    bool process();
    bool readHelper();

    // The question being asked, or nullptr. More of them wait their turn.
    const Request* current() const { return requests_.empty() ? nullptr : &requests_.front(); }
    // Sends the answer and wipes it. Nothing happens unless one is waited for.
    void respond(std::string& answer);
    void retry();
    void cancel();
    void nextUser();

private:
    Polkit() = default;
    void registerAgent();
    void startHelper();
    void stopHelper();
    void helperEnded(bool success);
    void finish(bool success);
    void reap();
    bool line(const std::string& text);  // true while the helper goes on

    static int onRegistered(sd_bus_message* reply, void* data, sd_bus_error* error);
    static int onOwner(sd_bus_message* signal, void* data, sd_bus_error* error);
    static int onBegin(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onCancel(sd_bus_message* call, void* data, sd_bus_error* error);
    static const sd_bus_vtable vtable_[];

    sd_bus* bus_ = nullptr;
    std::string session_;
    std::string owner_;  // polkitd's unique name: nobody else may ask
    std::deque<Request> requests_;
    int helperIn_ = -1, helperOut_ = -1;  // the same descriptor when it is a socket
    std::string buffer_;
    bool answered_ = false;  // this run of the helper got an answer
    std::vector<pid_t> children_;
    bool changed_ = false;
};
