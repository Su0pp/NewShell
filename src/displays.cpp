#include "displays.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <limits>
#include <string_view>
#include <utility>

#include <poll.h>

#include <nlohmann/json.hpp>

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace {
constexpr auto answerTime = 3s;
constexpr auto trialTime = 15s;
constexpr auto restoreDelay = 700ms;  // the compositor may still be settling

bool turned(int transform) { return transform % 2 == 1; }

std::string stateFile() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    return (state && *state ? std::string(state) : std::string(home ? home : "") + "/.local/state") +
           "/newshell/displays.json";
}

const char* text(const char* value) { return value ? value : ""; }
}  // namespace

int Displays::Setup::logicalWidth() const {
    return std::max(1, static_cast<int>(std::lround((turned(transform) ? height : width) / scale)));
}
int Displays::Setup::logicalHeight() const {
    return std::max(1, static_cast<int>(std::lround((turned(transform) ? width : height) / scale)));
}
bool Displays::Setup::same(const Setup& other) const {
    if (enabled != other.enabled) return false;
    if (!enabled) return true;
    // A scale travels in steps of 1/256, and compositors round refresh rates.
    return width == other.width && height == other.height && std::abs(refresh - other.refresh) <= 50 &&
           x == other.x && y == other.y && transform == other.transform && std::abs(scale - other.scale) < 0.006;
}

Displays::Displays(Connect connect, Truth truth, std::string file)
    : connect_(std::move(connect)), truth_(std::move(truth)), file_(file.empty() ? stateFile() : std::move(file)) {
    read();
    open();
}

Displays::~Displays() { shut(); }

void Displays::open() {
    static const zwlr_output_manager_v1_listener managerListener = {
        .head = onHead,
        .done = onDone,
        .finished = [](void* data, zwlr_output_manager_v1* object) {
            zwlr_output_manager_v1_destroy(object);
            static_cast<Displays*>(data)->manager_ = nullptr;
        },
    };
    static const wl_registry_listener registryListener = {
        .global =
            [](void* data, wl_registry* registry, std::uint32_t name, const char* interface, std::uint32_t version) {
                auto& self = *static_cast<Displays*>(data);
                if (std::string_view(interface) != zwlr_output_manager_v1_interface.name || self.manager_) return;
                self.manager_ = static_cast<zwlr_output_manager_v1*>(
                    wl_registry_bind(registry, name, &zwlr_output_manager_v1_interface, std::min(version, 2u)));
                zwlr_output_manager_v1_add_listener(self.manager_, &managerListener, data);
                ++self.revision_;
            },
        .global_remove = [](void*, wl_registry*, std::uint32_t) {},
    };
    display_ = connect_ ? connect_() : nullptr;
    if (!display_) return;
    registry_ = wl_display_get_registry(display_);
    wl_registry_add_listener(registry_, &registryListener, this);
    wl_display_flush(display_);
}

void Displays::shut() {
    if (pending_) zwlr_output_configuration_v1_destroy(pending_);
    pending_ = nullptr;
    for (const auto& head : heads_) {
        for (const auto& mode : head->modes)
            if (mode->object) zwlr_output_mode_v1_destroy(mode->object);
        if (head->object) zwlr_output_head_v1_destroy(head->object);
    }
    heads_.clear();
    if (manager_) zwlr_output_manager_v1_destroy(manager_);
    manager_ = nullptr;
    if (registry_) wl_registry_destroy(registry_);
    registry_ = nullptr;
    if (display_) {
        wl_display_flush(display_);
        wl_display_disconnect(display_);
    }
    display_ = nullptr;
    listed_ = false;
}

void Displays::letGo() {
    if (!asserted_) return;
    asserted_ = false;
    shut();
    reconnecting_ = true;
    open();
    if (!display_) reconnecting_ = false;
}

int Displays::fd() const { return display_ ? wl_display_get_fd(display_) : -1; }

void Displays::process() {
    if (!display_) return;
    while (wl_display_prepare_read(display_) != 0) {
        if (wl_display_dispatch_pending(display_) < 0) return shut();
    }
    wl_display_flush(display_);
    pollfd waiting{wl_display_get_fd(display_), POLLIN, 0};
    if (poll(&waiting, 1, 0) > 0) {
        if (wl_display_read_events(display_) < 0) return shut();
    } else {
        wl_display_cancel_read(display_);
    }
    if (wl_display_dispatch_pending(display_) < 0) return shut();
    if (display_) wl_display_flush(display_);
}

// ---- What the compositor says -----------------------------------------------------------

void Displays::onHead(void* data, zwlr_output_manager_v1*, zwlr_output_head_v1* object) {
    auto& self = *static_cast<Displays*>(data);
    static const zwlr_output_mode_v1_listener modeListener = {
        .size = [](void* d, zwlr_output_mode_v1*, std::int32_t w, std::int32_t h) {
            static_cast<RawMode*>(d)->mode.width = w;
            static_cast<RawMode*>(d)->mode.height = h;
        },
        .refresh = [](void* d, zwlr_output_mode_v1*, std::int32_t r) { static_cast<RawMode*>(d)->mode.refresh = r; },
        .preferred = [](void* d, zwlr_output_mode_v1*) { static_cast<RawMode*>(d)->mode.preferred = true; },
        .finished = [](void* d, zwlr_output_mode_v1*) { static_cast<RawMode*>(d)->gone = true; },
    };
    static const zwlr_output_head_v1_listener headListener = {
        .name = [](void* d, zwlr_output_head_v1*, const char* v) { static_cast<Head*>(d)->name = text(v); },
        .description = [](void* d, zwlr_output_head_v1*, const char* v) { static_cast<Head*>(d)->description = text(v); },
        .physical_size = [](void*, zwlr_output_head_v1*, std::int32_t, std::int32_t) {},
        .mode = [](void* d, zwlr_output_head_v1*, zwlr_output_mode_v1* mode) {
            auto raw = std::make_unique<RawMode>();
            raw->object = mode;
            zwlr_output_mode_v1_add_listener(mode, &modeListener, raw.get());
            static_cast<Head*>(d)->modes.push_back(std::move(raw));
        },
        .enabled = [](void* d, zwlr_output_head_v1*, std::int32_t v) { static_cast<Head*>(d)->enabled = v != 0; },
        .current_mode = [](void* d, zwlr_output_head_v1*, zwlr_output_mode_v1* v) { static_cast<Head*>(d)->current = v; },
        .position = [](void* d, zwlr_output_head_v1*, std::int32_t x, std::int32_t y) {
            static_cast<Head*>(d)->x = x;
            static_cast<Head*>(d)->y = y;
        },
        .transform = [](void* d, zwlr_output_head_v1*, std::int32_t v) { static_cast<Head*>(d)->transform = v; },
        .scale = [](void* d, zwlr_output_head_v1*, wl_fixed_t v) { static_cast<Head*>(d)->scale = wl_fixed_to_double(v); },
        .finished = [](void* d, zwlr_output_head_v1*) { static_cast<Head*>(d)->gone = true; },
        .make = [](void* d, zwlr_output_head_v1*, const char* v) { static_cast<Head*>(d)->make = text(v); },
        .model = [](void* d, zwlr_output_head_v1*, const char* v) { static_cast<Head*>(d)->model = text(v); },
        .serial_number = [](void* d, zwlr_output_head_v1*, const char* v) { static_cast<Head*>(d)->serial = text(v); },
    };
    auto head = std::make_unique<Head>();
    head->owner = &self;
    head->object = object;
    zwlr_output_head_v1_add_listener(object, &headListener, head.get());
    self.heads_.push_back(std::move(head));
}

void Displays::onDone(void* data, zwlr_output_manager_v1*, std::uint32_t serial) {
    auto& self = *static_cast<Displays*>(data);
    self.serial_ = serial;
    self.listed_ = true;
    self.reconnecting_ = false;
    self.collect();
}

void Displays::collect() {
    for (const auto& head : heads_) {
        std::erase_if(head->modes, [&](const auto& mode) {
            if (!mode->gone) return false;
            if (head->current == mode->object) head->current = nullptr;
            zwlr_output_mode_v1_destroy(mode->object);
            return true;
        });
    }
    std::erase_if(heads_, [](const auto& head) {
        if (!head->gone) return false;
        for (const auto& mode : head->modes) zwlr_output_mode_v1_destroy(mode->object);
        zwlr_output_head_v1_destroy(head->object);
        return true;
    });

    monitors_.clear();
    for (const auto& head : heads_) {
        Monitor monitor;
        monitor.name = head->name;
        const bool named = !head->model.empty() && head->model != "Unknown";
        monitor.title = named ? (head->make.empty() || head->make == "Unknown" ? "" : head->make + " ") + head->model
                              : head->description.empty() ? head->name : head->description;
        // Makers write their full company name into the monitor.
        for (const char* tail : {" Inc.", " Computer Inc", " COMPUTER INC", " Corporation", " Company", " Co., Ltd.", " Co Ltd", " Electronics"}) {
            if (const std::size_t at = monitor.title.find(tail); at != std::string::npos) monitor.title.erase(at, std::string(tail).size());
        }
        monitor.id = head->make + "|" + head->model + "|" + head->serial;
        monitor.now.name = head->name;
        monitor.now.enabled = head->enabled;
        monitor.now.x = head->x;
        monitor.now.y = head->y;
        monitor.now.transform = head->transform;
        monitor.now.scale = head->scale > 0 ? head->scale : 1;
        for (const auto& mode : head->modes) {
            if (std::ranges::find(monitor.modes, mode->mode) == monitor.modes.end()) monitor.modes.push_back(mode->mode);
            if (mode->object == head->current) {
                monitor.now.width = mode->mode.width;
                monitor.now.height = mode->mode.height;
                monitor.now.refresh = mode->mode.refresh;
            }
        }
        std::ranges::sort(monitor.modes, [](const Mode& a, const Mode& b) {
            if (a.width * a.height != b.width * b.height) return a.width * a.height > b.width * b.height;
            if (a.width != b.width) return a.width > b.width;
            return a.refresh > b.refresh;
        });
        // One that is off has no mode: it would come on with its preferred one.
        if (monitor.now.width == 0 && !monitor.modes.empty()) {
            const auto best = std::ranges::find_if(monitor.modes, &Mode::preferred);
            const Mode& mode = best == monitor.modes.end() ? monitor.modes.front() : *best;
            monitor.now.width = mode.width;
            monitor.now.height = mode.height;
            monitor.now.refresh = mode.refresh;
        }
        monitors_.push_back(std::move(monitor));
    }
    std::ranges::sort(monitors_, {}, &Monitor::name);
    // Two alike, without serial numbers: only the connector tells them apart.
    for (Monitor& monitor : monitors_) {
        const auto alike = std::ranges::count(monitors_, monitor.id, &Monitor::id);
        if (alike > 1 || monitor.id == "||" || monitor.id.ends_with("|Unknown|")) monitor.id += "@" + monitor.name;
    }
    applyTruth();
    ++revision_;

    if (resend_ && !pending_) {
        resend_ = false;
        if (send(wanted_)) return;
        answered(false, false);
        return;
    }
    const std::string now = key();
    if (now != knownKey_) {
        knownKey_ = now;
        // Another set of monitors: a trial for the old one makes no sense any more.
        if (state_ == State::Trial) {
            trialEnds_.reset();
            setState(State::Idle);
        }
        restoreSoon();
    }
}

// The compositor's own word goes over what it announced.
void Displays::applyTruth() {
    if (!truth_) return;
    std::vector<Setup> list = truth_();
    truthful_ = !list.empty();
    for (Setup& real : list) {
        const auto monitor = std::ranges::find(monitors_, real.name, &Monitor::name);
        if (monitor == monitors_.end()) continue;
        // One that is off may have lost its size; it keeps what it would come on with.
        if (real.width <= 0 || real.height <= 0) {
            real.width = monitor->now.width;
            real.height = monitor->now.height;
            real.refresh = monitor->now.refresh;
        }
        // Its refresh rate is rounded differently from the mode's.
        for (const Mode& mode : monitor->modes)
            if (mode.width == real.width && mode.height == real.height && std::abs(mode.refresh - real.refresh) <= 10) {
                real.refresh = mode.refresh;
                break;
            }
        monitor->now = std::move(real);
    }
}

void Displays::look() {
    lookAt_.reset();
    if (!truth_ || monitors_.empty()) return;
    const std::vector<Setup> before = current();
    applyTruth();
    if (!std::ranges::equal(before, current(), [](const Setup& a, const Setup& b) { return a.same(b); })) ++revision_;
}

void Displays::lookSoon() {
    if (truth_ && !lookAt_) lookAt_ = Clock::now() + 150ms;
}

std::vector<Displays::Setup> Displays::current() const {
    std::vector<Setup> list;
    for (const Monitor& monitor : monitors_) list.push_back(monitor.now);
    return list;
}

void Displays::setState(State state) {
    state_ = state;
    ++revision_;
}

// ---- Asking for a setup --------------------------------------------------------------------

bool Displays::send(const std::vector<Setup>& wanted) {
    if (!manager_ || !listed_ || pending_) return false;
    static const zwlr_output_configuration_v1_listener listener = {
        .succeeded = [](void* data, zwlr_output_configuration_v1*) { static_cast<Displays*>(data)->answered(true, false); },
        .failed = [](void* data, zwlr_output_configuration_v1*) { static_cast<Displays*>(data)->answered(false, false); },
        .cancelled = [](void* data, zwlr_output_configuration_v1*) { static_cast<Displays*>(data)->answered(false, true); },
    };
    const auto setupOf = [&](const Head& head) -> const Setup* {
        const auto found = std::ranges::find(wanted, head.name, &Setup::name);
        return found == wanted.end() ? nullptr : &*found;
    };
    if (std::ranges::none_of(heads_, [&](const auto& head) {
            const Setup* setup = setupOf(*head);
            return setup ? setup->enabled : head->enabled;
        }))
        return false;
    pending_ = zwlr_output_manager_v1_create_configuration(manager_, serial_);
    zwlr_output_configuration_v1_add_listener(pending_, &listener, this);
    std::vector<zwlr_output_configuration_head_v1*> parts;
    for (const auto& head : heads_) {
        const Setup* setup = setupOf(*head);
        if (setup ? !setup->enabled : !head->enabled) {
            zwlr_output_configuration_v1_disable_head(pending_, head->object);
            continue;
        }
        auto* part = zwlr_output_configuration_v1_enable_head(pending_, head->object);
        parts.push_back(part);
        if (!setup) continue;  // stays as it is
        const RawMode* best = nullptr;
        for (const auto& mode : head->modes) {
            if (mode->mode.width != setup->width || mode->mode.height != setup->height) continue;
            if (!best || std::abs(mode->mode.refresh - setup->refresh) < std::abs(best->mode.refresh - setup->refresh))
                best = mode.get();
        }
        if (best) zwlr_output_configuration_head_v1_set_mode(part, best->object);
        else if (setup->width > 0 && setup->height > 0 && head->modes.empty())
            zwlr_output_configuration_head_v1_set_custom_mode(part, setup->width, setup->height, setup->refresh);
        zwlr_output_configuration_head_v1_set_position(part, setup->x, setup->y);
        zwlr_output_configuration_head_v1_set_transform(part, setup->transform);
        zwlr_output_configuration_head_v1_set_scale(part, wl_fixed_from_double(setup->scale));
    }
    zwlr_output_configuration_v1_apply(pending_);
    asserted_ = true;
    answerBy_ = Clock::now() + answerTime;
    for (auto* part : parts) zwlr_output_configuration_head_v1_destroy(part);
    wl_display_flush(display_);
    return true;
}

bool Displays::attempt(const std::vector<Setup>& wanted) {
    if (pending_ || resend_ || state_ == State::Trial || state_ == State::Applying) return false;
    look();
    before_ = current();
    wanted_ = wanted;
    retries_ = 0;
    asked_ = Asked::Trial;
    if (!send(wanted_)) {
        asked_ = Asked::Nothing;
        return false;
    }
    setState(State::Applying);
    return true;
}

void Displays::answered(bool ok, bool cancelled) {
    if (pending_) zwlr_output_configuration_v1_destroy(pending_);
    pending_ = nullptr;
    answerBy_.reset();
    look();
    lookSoon();  // it may still be arranging them
    // Cancelled: something changed meanwhile, and the new list is on its way or here already.
    if (cancelled && retries_++ < 3) {
        resend_ = true;
        restoreAt_.reset();
        trialEnds_.reset();
        // Asked again from tick(), or as soon as the list comes.
        restoreAt_ = Clock::now() + 200ms;
        return;
    }
    const Asked asked = std::exchange(asked_, Asked::Nothing);
    if (asked == Asked::Trial) {
        if (ok) {
            trialEnds_ = Clock::now() + trialTime;
            setState(State::Trial);
        } else {
            std::fprintf(stderr, "displays: the compositor refused the setup\n");
            setState(State::Failed);
        }
    } else {
        if (!ok) std::fprintf(stderr, "displays: %s\n", asked == Asked::Back ? "could not go back" : "could not restore the setup");
        setState(State::Idle);
        // As it was before anything was asked: the compositor's config decides again.
        if (asked == Asked::Back && !remembered()) letGo_ = true;
    }
}

void Displays::finish() {
    const auto until = Clock::now() + 700ms;
    while (display_ && pending_ && Clock::now() < until) {
        pollfd waiting{wl_display_get_fd(display_), POLLIN, 0};
        poll(&waiting, 1, 20);
        process();
    }
}

int Displays::secondsLeft() const {
    if (!trialEnds_) return 0;
    const auto left = std::chrono::ceil<std::chrono::seconds>(*trialEnds_ - Clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void Displays::keep() {
    if (state_ != State::Trial) return;
    trialEnds_.reset();
    // What is on the screens is what was said yes to.
    look();
    std::vector<Setup> kept;
    for (const Setup& setup : current()) {
        const auto monitor = std::ranges::find(monitors_, setup.name, &Monitor::name);
        if (monitor == monitors_.end()) continue;
        Setup copy = setup;
        copy.name = monitor->id;
        kept.push_back(std::move(copy));
    }
    saved_[key()] = std::move(kept);
    write();
    setState(State::Idle);
}

void Displays::goBack() {
    if (state_ != State::Trial) return;
    trialEnds_.reset();
    wanted_ = before_;
    retries_ = 0;
    asked_ = Asked::Back;
    setState(State::Applying);
    if (!send(wanted_)) answered(false, false);
}

// ---- What is remembered -----------------------------------------------------------------

std::string Displays::key() const {
    std::vector<std::string> ids;
    for (const Monitor& monitor : monitors_) ids.push_back(monitor.id);
    std::ranges::sort(ids);
    std::string out;
    for (const std::string& id : ids) out += id + "\n";
    return out;
}

const std::vector<Displays::Setup>* Displays::saved() const {
    const auto found = saved_.find(key());
    return found == saved_.end() ? nullptr : &found->second;
}

bool Displays::remembered() const { return saved() != nullptr; }

void Displays::forget() {
    if (saved_.erase(key()) == 0) return;
    write();
    letGo_ = true;
    ++revision_;
}

void Displays::restoreSoon() {
    if (saved() && state_ == State::Idle) restoreAt_ = Clock::now() + restoreDelay;
}

void Displays::configReloaded() {
    restoreSoon();
    lookSoon();
}

int Displays::timeout() const {
    if (letGo_) return 0;
    std::optional<Clock::time_point> next = restoreAt_;
    for (const auto& other : {answerBy_, lookAt_})
        if (other) next = next ? std::min(*next, *other) : *other;
    if (trialEnds_) {
        // The seconds count down on screen.
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(*trialEnds_ - Clock::now()).count();
        const auto turn = Clock::now() + std::chrono::milliseconds(left <= 0 ? 0 : left % 1000 + 5);
        next = next ? std::min(*next, turn) : turn;
    }
    if (!next) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(*next - Clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void Displays::tick() {
    if (std::exchange(letGo_, false)) letGo();
    if (lookAt_ && Clock::now() >= *lookAt_) look();
    if (answerBy_ && Clock::now() >= *answerBy_) {
        // No answer: how things are says whether it was done.
        look();
        const std::vector<Setup> now = current();
        const bool done = std::ranges::all_of(wanted_, [&](const Setup& setup) {
            const auto found = std::ranges::find(now, setup.name, &Setup::name);
            return found == now.end() || found->same(setup);
        });
        answered(done, false);
    }
    if (trialEnds_) {
        if (Clock::now() >= *trialEnds_) goBack();
    }
    if (!restoreAt_ || Clock::now() < *restoreAt_) return;
    restoreAt_.reset();
    if (pending_) return;
    if (resend_) {
        resend_ = false;
        if (!send(wanted_)) answered(false, false);
        return;
    }
    const std::vector<Setup>* list = saved();
    if (!list || state_ != State::Idle) return;
    look();
    std::vector<Setup> wanted;
    bool differs = false;
    for (const Monitor& monitor : monitors_) {
        const auto found = std::ranges::find(*list, monitor.id, &Setup::name);
        if (found == list->end()) continue;
        Setup setup = *found;
        setup.name = monitor.name;
        differs |= !setup.same(monitor.now);
        wanted.push_back(std::move(setup));
    }
    // Hyprland has to be told once by every new connection, or its next look at the config undoes it.
    if (!differs && (!truthful_ || asserted_)) return;
    if (differs) std::fprintf(stderr, "displays: putting the remembered setup back\n");
    wanted_ = std::move(wanted);
    retries_ = 0;
    asked_ = Asked::Restore;
    if (!send(wanted_)) asked_ = Asked::Nothing;
}

void Displays::read() {
    std::ifstream in(file_);
    if (!in) return;
    const Json json = Json::parse(in, nullptr, false);
    if (!json.is_object()) return;
    const auto setups = json.find("setups");
    if (setups == json.end() || !setups->is_array()) return;
    try {
        for (const Json& entry : *setups) {
            std::vector<Setup> list;
            std::vector<std::string> ids;
            for (const Json& item : entry.at("monitors")) {
                Setup setup;
                setup.name = item.at("monitor").get<std::string>();
                setup.enabled = item.value("on", true);
                setup.width = item.value("width", 0);
                setup.height = item.value("height", 0);
                setup.refresh = item.value("refresh", 0);
                setup.x = item.value("x", 0);
                setup.y = item.value("y", 0);
                setup.transform = std::clamp(item.value("transform", 0), 0, 7);
                setup.scale = item.value("scale", 1.0);
                if (!(setup.scale >= 0.25 && setup.scale <= 10)) setup.scale = 1;
                ids.push_back(setup.name);
                list.push_back(std::move(setup));
            }
            std::ranges::sort(ids);
            std::string key;
            for (const std::string& id : ids) key += id + "\n";
            if (std::ranges::any_of(list, &Setup::enabled)) saved_[key] = std::move(list);
        }
    } catch (const Json::exception&) {
        std::fprintf(stderr, "displays: %s could not be read\n", file_.c_str());
    }
}

void Displays::write() const {
    Json setups = Json::array();
    for (const auto& [key, list] : saved_) {
        Json monitors = Json::array();
        for (const Setup& setup : list) {
            monitors.push_back({{"monitor", setup.name}, {"on", setup.enabled}, {"width", setup.width}, {"height", setup.height},
                                {"refresh", setup.refresh}, {"x", setup.x}, {"y", setup.y}, {"transform", setup.transform},
                                {"scale", setup.scale}});
        }
        setups.push_back({{"monitors", std::move(monitors)}});
    }
    std::error_code error;
    fs::create_directories(fs::path(file_).parent_path(), error);
    const std::string temporary = file_ + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return;
        out << Json{{"setups", std::move(setups)}}.dump(1, ' ', false, Json::error_handler_t::replace) << '\n';
    }
    fs::rename(temporary, file_, error);
}

// ---- Arithmetic -----------------------------------------------------------------------------

std::vector<double> Displays::scalesFor(int width, int height) {
    // Compositors count scales in steps of 1/120. One that leaves a fraction of a pixel is
    // refused or changed by Hyprland, so only those that divide evenly are offered.
    std::vector<double> scales;
    if (width <= 0 || height <= 0) return {1.0};
    for (const double wish : {0.5, 0.75, 1.0, 1.25, 4.0 / 3, 1.5, 1.75, 2.0, 2.5, 3.0, 4.0}) {
        double best = 0;
        for (int step = 60; step <= 480; ++step) {
            if (width * 120 % step != 0 || height * 120 % step != 0) continue;
            const double scale = step / 120.0;
            if (std::abs(scale - wish) < std::abs(best - wish)) best = scale;
        }
        // Too far from the wish: it belongs to another one. Nor may the desktop get tiny.
        if (best == 0 || std::abs(best - wish) > 0.13 || width / best < 640 || height / best < 360) continue;
        if (std::ranges::none_of(scales, [&](double s) { return std::abs(s - best) < 0.001; })) scales.push_back(best);
    }
    if (scales.empty()) scales.push_back(1.0);
    std::ranges::sort(scales);
    return scales;
}

void Displays::settle(std::vector<Setup>& setups, const std::string& moved) {
    const auto overlap = [](const Setup& a, const Setup& b) {
        return a.x < b.x + b.logicalWidth() && b.x < a.x + a.logicalWidth() && a.y < b.y + b.logicalHeight() &&
               b.y < a.y + a.logicalHeight();
    };
    const auto touches = [](const Setup& a, const Setup& b) {
        const int across = std::min(a.x + a.logicalWidth(), b.x + b.logicalWidth()) - std::max(a.x, b.x);
        const int down = std::min(a.y + a.logicalHeight(), b.y + b.logicalHeight()) - std::max(a.y, b.y);
        return (across == 0 && down > 0) || (down == 0 && across > 0);
    };
    // The others keep their places; what was moved (or, after it, whatever is loose) goes to the
    // nearest free place along the edge of one that is placed already.
    std::vector<Setup*> placed, waiting;
    for (Setup& setup : setups) {
        if (!setup.enabled) continue;
        (setup.name == moved ? waiting : placed).push_back(&setup);
    }
    if (placed.empty()) {
        placed = waiting;
        waiting.clear();
    }
    // Of the others, one group stays and what does not touch it or overlaps is placed again.
    std::vector<Setup*> group;
    if (!placed.empty()) {
        group.push_back(placed.front());
        bool grew = true;
        while (grew) {
            grew = false;
            for (Setup* setup : placed) {
                if (std::ranges::find(group, setup) != group.end()) continue;
                const bool clear = std::ranges::none_of(group, [&](Setup* g) { return overlap(*g, *setup); });
                if (clear && std::ranges::any_of(group, [&](Setup* g) { return touches(*g, *setup); })) {
                    group.push_back(setup);
                    grew = true;
                }
            }
        }
        // One held together by the moved monitor alone is looked at after it.
        for (Setup* setup : placed)
            if (std::ranges::find(group, setup) == group.end()) waiting.push_back(setup);
    }
    for (Setup* setup : waiting) {
        const auto fits = [&] {
            return std::ranges::none_of(group, [&](Setup* g) { return overlap(*g, *setup); }) &&
                   std::ranges::any_of(group, [&](Setup* g) { return touches(*g, *setup); });
        };
        if (!fits()) {
            const int w = setup->logicalWidth(), h = setup->logicalHeight();
            const int fromX = setup->x, fromY = setup->y;
            double nearest = std::numeric_limits<double>::max();
            int bestX = fromX, bestY = fromY;
            const auto consider = [&](int x, int y) {
                setup->x = x;
                setup->y = y;
                if (!fits()) return;
                const double distance = std::hypot(x - fromX, y - fromY);
                if (distance < nearest) {
                    nearest = distance;
                    bestX = x;
                    bestY = y;
                }
            };
            // Beside each edge of each placed one, as near as it was, or in line with a corner of any.
            for (const Setup* g : group) {
                const int gw = g->logicalWidth(), gh = g->logicalHeight();
                std::vector<int> xs{std::clamp(fromX, g->x - w + 1, g->x + gw - 1)}, ys{std::clamp(fromY, g->y - h + 1, g->y + gh - 1)};
                for (const Setup* o : group) {
                    xs.insert(xs.end(), {o->x, o->x + o->logicalWidth() - w, o->x + o->logicalWidth(), o->x - w});
                    ys.insert(ys.end(), {o->y, o->y + o->logicalHeight() - h, o->y + o->logicalHeight(), o->y - h});
                }
                for (const int x : xs) {
                    consider(x, g->y - h);
                    consider(x, g->y + gh);
                }
                for (const int y : ys) {
                    consider(g->x - w, y);
                    consider(g->x + gw, y);
                }
            }
            setup->x = bestX;
            setup->y = bestY;
        }
        group.push_back(setup);
    }
    // The corner of it all is at 0, 0.
    if (group.empty()) return;
    int left = std::numeric_limits<int>::max(), top = left;
    for (const Setup* setup : group) {
        left = std::min(left, setup->x);
        top = std::min(top, setup->y);
    }
    for (Setup* setup : group) {
        setup->x -= left;
        setup->y -= top;
    }
}
