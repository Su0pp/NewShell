#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "protocols.hpp"

// The monitors and how they are set up, through wlr-output-management (Hyprland, niri, sway).
//
// A new setup is tried first: unless keep() follows within 15 seconds the old one comes back, so a
// picture nobody can see is never final. What is kept is remembered for that set of monitors, and put
// back when the shell starts, when the same monitors are connected again and after the compositor
// has read its config again (which undoes it).
//
// This has a connection to the compositor of its own. Hyprland holds on to what a program asked for
// until that program disconnects, over its own config: closing this one is how to let go of the monitors
// without ending the shell.
class Displays {
public:
    struct Mode {
        int width = 0, height = 0;
        int refresh = 0;  // in mHz, 0 when unknown
        bool preferred = false;
        bool operator==(const Mode&) const = default;
    };
    // How one monitor is, or should be, set up. The position is in logical pixels.
    struct Setup {
        std::string name;
        bool enabled = true;
        int width = 0, height = 0, refresh = 0;
        int x = 0, y = 0;
        int transform = 0;  // wl_output.transform
        double scale = 1;
        // The size on the desktop: turned and scaled.
        int logicalWidth() const;
        int logicalHeight() const;
        bool same(const Setup& other) const;
    };
    struct Monitor {
        std::string name;    // "DP-1"
        std::string title;   // "Dell U2720Q"
        std::string id;      // tells it apart from others, also on another connector
        std::vector<Mode> modes;
        Setup now;
    };
    enum class State { Idle, Applying, Trial, Failed };

    // False when the compositor does not let programs do this.
    bool available() const { return manager_ != nullptr || reconnecting_; }
    int fd() const;  // readable when the compositor has said something
    void process();
    // Something about the monitors may have changed: looks again now, or in a moment.
    void look();
    void lookSoon();

    // Makes a connection, or nullptr.
    using Connect = std::function<wl_display*()>;
    // How the monitors really are, from the compositor's own interface; empty when it cannot say. For
    // Hyprland, which announces that it is done before it has begun, and nothing afterwards.
    using Truth = std::function<std::vector<Setup>()>;
    explicit Displays(Connect connect, Truth truth = {}, std::string file = "");
    ~Displays();
    Displays(const Displays&) = delete;
    Displays& operator=(const Displays&) = delete;

    // In the order of their names; empty until the compositor has listed them.
    const std::vector<Monitor>& monitors() const { return monitors_; }
    std::vector<Setup> current() const;
    // Counts every change to monitors(), and to state().
    unsigned revision() const { return revision_; }

    State state() const { return state_; }
    // Tries a setup. False when it cannot be asked for (no monitor would be left on, one is
    // already being tried).
    bool attempt(const std::vector<Setup>& wanted);
    int secondsLeft() const;  // of the trial
    void keep();
    void goBack();
    // Waits until what was asked last is done, but not for long: for when the shell ends.
    void finish();
    void acknowledge() { if (state_ == State::Failed) setState(State::Idle); }

    // Whether a setup is remembered for the monitors connected now, and forgetting it: from then on
    // the compositor's config decides again (once it is read again).
    bool remembered() const;
    void forget();

    // The compositor has read its config again.
    void configReloaded();
    int timeout() const;
    void tick();

    // The scales that give this size whole logical pixels, close to the usual steps.
    static std::vector<double> scalesFor(int width, int height);
    // Keeps monitors from overlapping and the arrangement in one piece, with its corner at 0, 0.
    static void settle(std::vector<Setup>& setups, const std::string& moved);

private:
    struct RawMode {
        zwlr_output_mode_v1* object = nullptr;
        Mode mode;
        bool gone = false;
    };
    struct Head {
        Displays* owner = nullptr;
        zwlr_output_head_v1* object = nullptr;
        std::string name, description, make, model, serial;
        std::vector<std::unique_ptr<RawMode>> modes;
        zwlr_output_mode_v1* current = nullptr;
        bool enabled = false, gone = false;
        int x = 0, y = 0, transform = 0;
        double scale = 1;
    };
    using Clock = std::chrono::steady_clock;

    void open();
    void shut();
    void letGo();  // of the monitors: a new connection has asked for nothing yet
    void applyTruth();
    void collect();  // turns what the compositor said into monitors_
    void setState(State state);
    bool send(const std::vector<Setup>& wanted);
    void answered(bool ok, bool cancelled);
    std::string key() const;
    const std::vector<Setup>* saved() const;
    void restoreSoon();
    void read();
    void write() const;

    static void onHead(void* data, zwlr_output_manager_v1*, zwlr_output_head_v1* object);
    static void onDone(void* data, zwlr_output_manager_v1*, std::uint32_t serial);

    Connect connect_;
    Truth truth_;
    bool truthful_ = false;  // it knows: this is Hyprland
    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    zwlr_output_manager_v1* manager_ = nullptr;
    bool reconnecting_ = false;  // the old list stands until the new one is there
    bool letGo_ = false;         // to be done outside of any event of this connection
    bool asserted_ = false;      // something was asked for over this connection
    std::vector<std::unique_ptr<Head>> heads_;
    std::uint32_t serial_ = 0;
    bool listed_ = false;
    std::vector<Monitor> monitors_;
    unsigned revision_ = 0;

    State state_ = State::Idle;
    enum class Asked { Nothing, Trial, Back, Restore } asked_ = Asked::Nothing;
    zwlr_output_configuration_v1* pending_ = nullptr;
    std::vector<Setup> wanted_, before_;
    int retries_ = 0;
    bool resend_ = false;  // the monitors changed while asking: once more with the next list
    std::optional<Clock::time_point> trialEnds_;
    std::optional<Clock::time_point> restoreAt_;
    std::optional<Clock::time_point> answerBy_;  // the compositor has said nothing by then
    std::optional<Clock::time_point> lookAt_;
    std::string knownKey_;

    std::string file_;
    std::map<std::string, std::vector<Setup>> saved_;  // by key(); a setup's name is the monitor's id there
};
