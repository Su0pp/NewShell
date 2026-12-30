#include "idle.hpp"

#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "app.hpp"
#include "dbus.hpp"
#include "programname.hpp"
#include "settings.hpp"

namespace {

using namespace std::chrono_literals;

constexpr float darkest = 0.65f;
constexpr auto dimTime = 900ms;

// A minute, in milliseconds; NEWSHELL_IDLE_MINUTE makes it shorter for tests.
std::int64_t minute() {
    static const std::int64_t length = [] {
        const char* text = std::getenv("NEWSHELL_IDLE_MINUTE");
        const long value = text ? std::atol(text) : 0;
        return value > 0 ? std::int64_t{value} : std::int64_t{60000};
    }();
    return length;
}

}  // namespace

const sd_bus_vtable Idle::vtable_[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Inhibit", "ss", "u", onInhibit, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("UnInhibit", "u", "", onRelease, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("GetActive", "", "b", onGetActive, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("SimulateUserActivity", "", "", onQuiet, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

Idle::Idle(App& app, ext_idle_notifier_v1* notifier, zwlr_output_power_manager_v1* power, wl_seat* seat, wl_shm* shm)
    : app_(app), notifier_(notifier), power_(power), seat_(seat), shm_(shm) {
    for (int i = 0; i < stageCount; ++i) {
        waits_[i].owner = this;
        waits_[i].stage = static_cast<Stage>(i);
    }
    if (!notifier_)
        std::fprintf(stderr, "idle: the compositor does not support ext-idle-notify-v1; nothing dims or locks by itself\n");
    openBus();
}

Idle::~Idle() {
    for (Wait& wait : waits_)
        if (wait.notification) ext_idle_notification_v1_destroy(wait.notification);
    undim();
    screensOn();  // never leave them dark behind us
    for (wl_buffer* buffer : shadeBuffers_) wl_buffer_destroy(buffer);
    for (auto& [cookie, inhibitor] : inhibitors_) sd_bus_track_unref(inhibitor.track);
    sd_bus_flush_close_unref(bus_);
}

// ---- Waiting ------------------------------------------------------------------------------

void Idle::arm(Stage stage, std::int64_t milliseconds) {
    Wait& wait = waits_[stage];
    if (wait.milliseconds == milliseconds) return;
    if (wait.notification) ext_idle_notification_v1_destroy(wait.notification);
    wait.notification = nullptr;
    wait.milliseconds = milliseconds;
    if (milliseconds <= 0 || !notifier_ || !seat_) return;
    static const ext_idle_notification_v1_listener listener = {
        .idled =
            [](void* data, ext_idle_notification_v1*) {
                auto& self = *static_cast<Wait*>(data);
                self.owner->reached(self.stage);
            },
        .resumed = [](void* data, ext_idle_notification_v1*) { static_cast<Wait*>(data)->owner->active(); },
    };
    const auto time = static_cast<std::uint32_t>(std::clamp<std::int64_t>(milliseconds, 1, 0x7fffffff));
    wait.notification = ext_idle_notifier_v1_get_idle_notification(notifier_, time, seat_);
    ext_idle_notification_v1_add_listener(wait.notification, &listener, &wait);
}

std::string Idle::held() const {
    if (app_.caffeine()) return "caffeine";
    if (app_.gameMode()) return "game mode";
    if (app_.recording()) return "recording the screen";
    if (!inhibitors_.empty()) return inhibitors_.begin()->second.who;
    if (app_.idleBlocked()) return "a logind inhibitor";
    return {};
}

void Idle::update() {
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            for (auto& [cookie, inhibitor] : inhibitors_) sd_bus_track_unref(inhibitor.track);
            inhibitors_.clear();
            bus_ = sd_bus_close_unref(bus_);
        }
    }

    // Holding is not waiting at all, so when it ends every wait starts from the beginning.
    std::string hold = held();
    if (hold != hold_) {
        if (hold_.empty()) {
            std::fprintf(stderr, "idle: held by %s\n", hold.c_str());
            active();
        } else if (hold.empty()) {
            std::fprintf(stderr, "idle: counting again\n");
        }
        hold_ = std::move(hold);
    }
    const Settings& settings = Settings::get();
    const bool wait = hold_.empty();
    const bool locked = app_.isLocked();
    const auto length = [&](const char* key) {
        return static_cast<std::int64_t>(std::llround(settings.value(key) * static_cast<double>(minute())));
    };
    std::int64_t off = length("idleScreensOff");
    if (const std::int64_t sooner = length("idleScreensOffLocked"); locked && sooner > 0)
        off = off > 0 ? std::min(off, sooner) : sooner;
    // Music that plays on with the screens off should not be cut short by sleep.
    const bool playing = app_.media() && app_.media()->playing();
    arm(Dim, wait && !locked ? length("idleDim") : 0);
    arm(Lock, wait && !locked ? length("idleLock") : 0);
    arm(Off, wait ? off : 0);
    arm(Sleep, wait && !playing ? length("idleSleep") : 0);
    // While something is dimmed or off, a short wait of its own tells when someone is back; the one that
    // led here may have been replaced since.
    arm(Activity, dimmed_ || off_ ? 100 : 0);

    if (dimmed_ && locked) undim();  // the lock screen covers it
    for (auto& shade : shades_) paint(*shade);
}

int Idle::timeout() const {
    int wait = dbus::timeout(bus_);
    if (dimmed_ && std::chrono::steady_clock::now() - dimStart_ < dimTime + 100ms)
        wait = wait < 0 ? 40 : std::min(wait, 40);
    return wait;
}

// hypridle and swayidle do the same job; two at once would lock twice and fight over the screens.
bool Idle::someoneElse() {
    std::error_code error;
    for (const auto& entry : std::filesystem::directory_iterator("/proc", error)) {
        const std::string name = entry.path().filename().string();
        if (name.empty() || name[0] < '0' || name[0] > '9') continue;
        std::ifstream comm(entry.path() / "comm");
        std::string program;
        std::getline(comm, program);
        if (!isProgram(program, "hypridle") && !isProgram(program, "swayidle")) continue;
        program = programName(program);
        struct stat info {};
        if (stat(entry.path().c_str(), &info) != 0 || info.st_uid != getuid()) continue;
        if (!toldElse_) std::fprintf(stderr, "idle: %s is running, so this is left to it\n", program.c_str());
        toldElse_ = true;
        return true;
    }
    toldElse_ = false;
    return false;
}

void Idle::reached(Stage stage) {
    if (stage == Activity || someoneElse()) return;
    switch (stage) {
        case Dim:
            if (off_ || app_.isLocked()) break;
            std::fprintf(stderr, "idle: dim\n");
            dim();
            break;
        case Lock:
            std::fprintf(stderr, "idle: lock\n");
            app_.lockSoon();
            break;
        case Off:
            std::fprintf(stderr, "idle: screens off\n");
            screensOff();
            break;
        case Sleep:
            std::fprintf(stderr, "idle: sleep\n");
            app_.suspend();
            break;
        default: break;
    }
}

void Idle::active() {
    if (dimmed_ || off_) std::fprintf(stderr, "idle: back\n");
    undim();
    screensOn();
}

void Idle::woke() {
    active();
    for (int i = 0; i < stageCount; ++i) arm(static_cast<Stage>(i), 0);  // update() sets them again
}

void Idle::outputRemoved(wl_output* output) {
    std::erase_if(shades_, [&](const auto& shade) {
        if (shade->output != output) return false;
        if (shade->viewport) wp_viewport_destroy(shade->viewport);
        if (shade->layer) zwlr_layer_surface_v1_destroy(shade->layer);
        if (shade->surface) wl_surface_destroy(shade->surface);
        return true;
    });
    std::erase_if(powers_, [&](const auto& power) {
        if (power->output != output) return false;
        if (power->object) zwlr_output_power_v1_destroy(power->object);
        return true;
    });
}

// ---- Dimming --------------------------------------------------------------------------------

// A black layer that grows darker, over every monitor. It works on any screen (a desktop monitor has no
// backlight the system can reach) and lets everything through, so the first movement is not lost.
void Idle::dim() {
    if (dimmed_ || !shm_ || !app_.viewporter()) return;
    if (shadeBuffers_.empty()) {
        constexpr int size = (shadeLevels + 1) * 4;
        const int fd = memfd_create("newshell-shade", MFD_CLOEXEC);
        if (fd < 0) return;
        std::uint32_t pixels[shadeLevels + 1];
        for (int i = 0; i <= shadeLevels; ++i)
            pixels[i] = static_cast<std::uint32_t>(std::lround(255 * darkest * static_cast<float>(i) / shadeLevels)) << 24;
        if (write(fd, pixels, size) != size) {
            close(fd);
            return;
        }
        wl_shm_pool* pool = wl_shm_create_pool(shm_, fd, size);
        for (int i = 0; i <= shadeLevels; ++i)
            shadeBuffers_.push_back(wl_shm_pool_create_buffer(pool, i * 4, 1, 1, 4, WL_SHM_FORMAT_ARGB8888));
        wl_shm_pool_destroy(pool);
        close(fd);
    }
    static const zwlr_layer_surface_v1_listener listener = {
        .configure =
            [](void* data, zwlr_layer_surface_v1* layer, std::uint32_t serial, std::uint32_t width, std::uint32_t height) {
                auto& shade = *static_cast<Shade*>(data);
                zwlr_layer_surface_v1_ack_configure(layer, serial);
                shade.width = static_cast<int>(width);
                shade.height = static_cast<int>(height);
                shade.level = -1;
                shade.owner->paint(shade);
            },
        .closed = [](void* data, zwlr_layer_surface_v1*) { static_cast<Shade*>(data)->width = 0; },
    };
    for (const auto& [output, name] : app_.outputHandles()) {
        auto shade = std::make_unique<Shade>();
        shade->owner = this;
        shade->output = output;
        shade->surface = wl_compositor_create_surface(app_.compositor());
        shade->viewport = wp_viewporter_get_viewport(app_.viewporter(), shade->surface);
        shade->layer = zwlr_layer_shell_v1_get_layer_surface(app_.layerShell(), shade->surface, output,
                                                             ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-dim");
        zwlr_layer_surface_v1_add_listener(shade->layer, &listener, shade.get());
        zwlr_layer_surface_v1_set_anchor(shade->layer,
                                         ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                             ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_exclusive_zone(shade->layer, -1);
        wl_region* none = wl_compositor_create_region(app_.compositor());
        wl_surface_set_input_region(shade->surface, none);
        wl_region_destroy(none);
        wl_surface_commit(shade->surface);
        shades_.push_back(std::move(shade));
    }
    dimStart_ = std::chrono::steady_clock::now();
    dimmed_ = true;
}

void Idle::paint(Shade& shade) {
    if (shade.width <= 0 || shade.height <= 0) return;
    const float t = std::chrono::duration<float>(std::chrono::steady_clock::now() - dimStart_) /
                    std::chrono::duration<float>(dimTime);
    const int level = std::clamp(static_cast<int>(std::lround(t * shadeLevels)), 0, shadeLevels);
    if (level == shade.level) return;
    shade.level = level;
    wp_viewport_set_destination(shade.viewport, shade.width, shade.height);
    wl_surface_attach(shade.surface, shadeBuffers_[static_cast<std::size_t>(level)], 0, 0);
    wl_surface_damage_buffer(shade.surface, 0, 0, 1, 1);
    wl_surface_commit(shade.surface);
}

void Idle::undim() {
    for (auto& shade : shades_) {
        if (shade->viewport) wp_viewport_destroy(shade->viewport);
        if (shade->layer) zwlr_layer_surface_v1_destroy(shade->layer);
        if (shade->surface) wl_surface_destroy(shade->surface);
    }
    shades_.clear();
    dimmed_ = false;
}

// ---- The screens ----------------------------------------------------------------------------

void Idle::screensOff() {
    if (off_) return;
    if (!power_) {
        std::fprintf(stderr, "idle: the compositor does not support wlr-output-power-management-v1\n");
        return;
    }
    static const zwlr_output_power_v1_listener listener = {
        .mode = [](void*, zwlr_output_power_v1*, std::uint32_t) {},
        .failed =
            [](void* data, zwlr_output_power_v1* object) {
                static_cast<Power*>(data)->object = nullptr;
                zwlr_output_power_v1_destroy(object);
            },
    };
    for (const auto& [output, name] : app_.outputHandles()) {
        auto power = std::make_unique<Power>();
        power->owner = this;
        power->output = output;
        power->object = zwlr_output_power_manager_v1_get_output_power(power_, output);
        zwlr_output_power_v1_add_listener(power->object, &listener, power.get());
        zwlr_output_power_v1_set_mode(power->object, ZWLR_OUTPUT_POWER_V1_MODE_OFF);
        powers_.push_back(std::move(power));
    }
    off_ = true;
}

void Idle::screensOn() {
    for (auto& power : powers_) {
        if (!power->object) continue;
        zwlr_output_power_v1_set_mode(power->object, ZWLR_OUTPUT_POWER_V1_MODE_ON);
        zwlr_output_power_v1_destroy(power->object);
    }
    powers_.clear();
    off_ = false;
    app_.flushDisplay();
}

// ---- Programs that ask to stay awake over D-Bus ---------------------------------------------

void Idle::openBus() {
    if (sd_bus_open_user(&bus_) < 0) {
        bus_ = nullptr;
        return;
    }
    bool ours = true;
    // Both paths are in use: Firefox and others ask at the short one.
    for (const char* path : {"/org/freedesktop/ScreenSaver", "/ScreenSaver"})
        ours = ours && sd_bus_add_object_vtable(bus_, nullptr, path, "org.freedesktop.ScreenSaver", vtable_, this) >= 0;
    if (!ours || sd_bus_request_name(bus_, "org.freedesktop.ScreenSaver", 0) < 0) {
        std::fprintf(stderr, "idle: something else provides org.freedesktop.ScreenSaver\n");
        bus_ = sd_bus_flush_close_unref(bus_);
    }
}

int Idle::onInhibit(sd_bus_message* call, void* data, sd_bus_error*) {
    auto& idle = *static_cast<Idle*>(data);
    const char *who = nullptr, *why = nullptr;
    if (const int result = sd_bus_message_read(call, "ss", &who, &why); result < 0) return result;
    if (idle.inhibitors_.size() >= 256) return -ENOBUFS;
    Inhibitor inhibitor;
    inhibitor.who = dbus::clipped(who, 80);
    if (inhibitor.who.empty()) inhibitor.who = "a program";
    // When the program ends without letting go, it is let go for it.
    if (sd_bus_track_new(idle.bus_, &inhibitor.track, onGone, data) < 0 || sd_bus_track_add_sender(inhibitor.track, call) < 0) {
        sd_bus_track_unref(inhibitor.track);
        return -ENOMEM;
    }
    const std::uint32_t cookie = idle.nextCookie_++;
    std::fprintf(stderr, "idle: %s asks to stay awake (%s)\n", inhibitor.who.c_str(), dbus::clipped(why, 120).c_str());
    idle.inhibitors_[cookie] = std::move(inhibitor);
    return sd_bus_reply_method_return(call, "u", cookie);
}

int Idle::onRelease(sd_bus_message* call, void* data, sd_bus_error* error) {
    auto& idle = *static_cast<Idle*>(data);
    std::uint32_t cookie = 0;
    if (const int result = sd_bus_message_read(call, "u", &cookie); result < 0) return result;
    const auto found = idle.inhibitors_.find(cookie);
    // Only whoever asked may take it back.
    if (found == idle.inhibitors_.end() || sd_bus_track_count_sender(found->second.track, call) <= 0)
        return sd_bus_error_set(error, SD_BUS_ERROR_INVALID_ARGS, "No such cookie");
    sd_bus_track_unref(found->second.track);
    idle.inhibitors_.erase(found);
    return sd_bus_reply_method_return(call, "");
}

int Idle::onGone(sd_bus_track* track, void* data) {
    auto& idle = *static_cast<Idle*>(data);
    for (auto it = idle.inhibitors_.begin(); it != idle.inhibitors_.end(); ++it) {
        if (it->second.track != track) continue;
        sd_bus_track_unref(track);
        idle.inhibitors_.erase(it);
        break;
    }
    return 0;
}

int Idle::onGetActive(sd_bus_message* call, void* data, sd_bus_error*) {
    return sd_bus_reply_method_return(call, "b", static_cast<Idle*>(data)->app_.isLocked() ? 1 : 0);
}

int Idle::onQuiet(sd_bus_message* call, void*, sd_bus_error*) { return sd_bus_reply_method_return(call, ""); }
