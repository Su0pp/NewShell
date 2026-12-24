#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "protocols.hpp"

class App;

// What happens when nobody touches the computer: the screens dim, lock and switch off, and the
// computer sleeps, each after its own time. The compositor does the waiting (ext-idle-notify), and
// it already leaves out the time a video or a game asks it to stay awake. Programs that ask over
// D-Bus instead (org.freedesktop.ScreenSaver, or logind) are heard here.
class Idle {
public:
    Idle(App& app, ext_idle_notifier_v1* notifier, zwlr_output_power_manager_v1* power, wl_seat* seat, wl_shm* shm);
    ~Idle();
    Idle(const Idle&) = delete;
    Idle& operator=(const Idle&) = delete;

    // Once every round of the event loop: follows the settings, the lock and whoever asks to stay awake.
    void update();
    int timeout() const;
    int fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }
    short events() const { return static_cast<short>(bus_ ? sd_bus_get_events(bus_) : 0); }
    void outputRemoved(wl_output* output);
    // The computer has woken up: the screens come on and every wait starts over.
    void woke();

private:
    enum Stage { Dim, Lock, Off, Sleep, Activity, stageCount };
    struct Wait {
        Idle* owner = nullptr;
        Stage stage = Dim;
        ext_idle_notification_v1* notification = nullptr;
        std::int64_t milliseconds = 0;  // 0: not waiting
    };
    struct Shade {  // the dark layer over one monitor
        Idle* owner = nullptr;
        wl_output* output = nullptr;
        wl_surface* surface = nullptr;
        zwlr_layer_surface_v1* layer = nullptr;
        wp_viewport* viewport = nullptr;
        int width = 0, height = 0;
        int level = -1;
    };
    struct Power {
        Idle* owner = nullptr;
        wl_output* output = nullptr;
        zwlr_output_power_v1* object = nullptr;
    };
    struct Inhibitor {
        std::string who;
        sd_bus_track* track = nullptr;
    };

    void arm(Stage stage, std::int64_t milliseconds);
    void reached(Stage stage);
    void active();  // someone is back
    std::string held() const;  // why nothing should happen now, or empty
    void dim();
    void undim();
    void paint(Shade& shade);
    void screensOff();
    void screensOn();
    bool someoneElse();

    void openBus();
    static int onInhibit(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onRelease(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onGetActive(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onQuiet(sd_bus_message* call, void* data, sd_bus_error* error);
    static int onGone(sd_bus_track* track, void* data);
    static const sd_bus_vtable vtable_[];

    App& app_;
    ext_idle_notifier_v1* notifier_;
    zwlr_output_power_manager_v1* power_;
    wl_seat* seat_;
    wl_shm* shm_;
    Wait waits_[stageCount];
    std::string hold_;

    static constexpr int shadeLevels = 20;
    std::vector<wl_buffer*> shadeBuffers_;
    std::vector<std::unique_ptr<Shade>> shades_;
    std::chrono::steady_clock::time_point dimStart_{};
    bool dimmed_ = false;
    std::vector<std::unique_ptr<Power>> powers_;
    bool off_ = false;
    bool toldElse_ = false;

    sd_bus* bus_ = nullptr;
    std::uint32_t nextCookie_ = 1;
    std::map<std::uint32_t, Inhibitor> inhibitors_;
};
