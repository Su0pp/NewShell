#include "greeter.hpp"

#include <fcntl.h>
#include <pwd.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <nlohmann/json.hpp>
#include <set>
#include <stdexcept>

#include "app.hpp"

namespace fs = std::filesystem;
using Json = nlohmann::json;
using namespace std::chrono_literals;

namespace greeter {
namespace {

std::string env(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

std::string readAll(const std::string& path, std::size_t most) {
    std::error_code error;
    if (!fs::is_regular_file(path, error) || fs::file_size(path, error) > most) return {};
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

bool inPath(const std::string& program) {
    if (program.starts_with('/')) return access(program.c_str(), X_OK) == 0;
    std::string path = env("PATH");
    if (path.empty()) path = "/usr/local/bin:/usr/bin:/bin";
    for (std::size_t at = 0; at <= path.size();) {
        const std::size_t end = std::min(path.find(':', at), path.size());
        if (end > at && access((path.substr(at, end - at) + "/" + program).c_str(), X_OK) == 0) return true;
        at = end + 1;
    }
    return false;
}

std::optional<Session> sessionFrom(const fs::path& path) {
    std::ifstream in(path);
    Session session;
    session.id = path.stem().string();
    bool inside = false, hidden = false;
    std::string tryExec;
    for (std::string line; std::getline(in, line);) {
        if (line.ends_with('\r')) line.pop_back();
        if (line.starts_with('[')) {
            inside = line == "[Desktop Entry]";
            continue;
        }
        const std::size_t equals = line.find('=');
        if (!inside || equals == std::string::npos) continue;
        std::string key = line.substr(0, equals), value = line.substr(equals + 1);
        while (key.ends_with(' ')) key.pop_back();
        while (value.starts_with(' ')) value.erase(0, 1);
        if (key == "Name") session.name = value;
        else if (key == "TryExec") tryExec = value;
        else if (key == "Hidden" || key == "NoDisplay") hidden |= value == "true";
        else if (key == "Exec") {
            // Without the marks for files (%u and the like); "%%" is a percent sign.
            for (std::size_t i = 0; i < value.size(); ++i) {
                if (value[i] != '%') session.command += value[i];
                else if (++i < value.size() && value[i] == '%') session.command += '%';
            }
        } else if (key == "DesktopNames") {
            for (std::size_t at = 0; at < value.size();) {
                const std::size_t end = std::min(value.find(';', at), value.size());
                if (end > at) session.desktops.push_back(value.substr(at, end - at));
                at = end + 1;
            }
        }
    }
    while (session.command.ends_with(' ')) session.command.pop_back();
    if (hidden || session.command.empty() || (!tryExec.empty() && !inPath(tryExec))) return std::nullopt;
    if (session.name.empty()) session.name = session.id;
    if (session.desktops.empty()) session.desktops.push_back(session.id);
    return session;
}

}  // namespace

std::string folder() {
    const std::string chosen = env("NEWSHELL_GREETER_DIR");
    return chosen.empty() ? "/var/lib/newshell-greeter" : chosen;
}

std::vector<Account> accounts() {
    std::vector<Account> out;
    std::set<std::string> seen;
    setpwent();
    while (const passwd* entry = getpwent()) {
        const std::string shell = entry->pw_shell ? entry->pw_shell : "";
        if (entry->pw_uid < 1000 || entry->pw_uid >= 60000 || shell.ends_with("nologin") || shell.ends_with("/false")) continue;
        std::string name = entry->pw_gecos ? entry->pw_gecos : "";
        name.resize(std::min(name.find(','), name.size()));
        if (!seen.insert(entry->pw_name).second) continue;
        out.push_back({entry->pw_name, name.empty() ? entry->pw_name : name});
        if (out.size() >= 200) break;
    }
    endpwent();
    std::ranges::sort(out, {}, &Account::login);
    return out;
}

std::vector<Session> sessions() {
    std::string folders = env("NEWSHELL_SESSION_DIRS");
    if (folders.empty()) {
        std::string data = env("XDG_DATA_DIRS");
        if (data.empty()) data = "/usr/local/share:/usr/share";
        for (std::size_t at = 0; at < data.size();) {
            const std::size_t end = std::min(data.find(':', at), data.size());
            if (end > at) folders += data.substr(at, end - at) + "/wayland-sessions:";
            at = end + 1;
        }
        folders += "/usr/local/share/wayland-sessions:/usr/share/wayland-sessions";
    }
    std::vector<Session> out;
    std::set<std::string> seen;
    for (std::size_t at = 0; at < folders.size();) {
        const std::size_t end = std::min(folders.find(':', at), folders.size());
        std::error_code error;
        for (fs::directory_iterator it(folders.substr(at, end - at), error); !error && it != fs::directory_iterator(); it.increment(error)) {
            // The first folder with a name has the say, also to hide one.
            if (it->path().extension() != ".desktop" || !seen.insert(it->path().filename().string()).second) continue;
            if (auto session = sessionFrom(it->path())) out.push_back(std::move(*session));
        }
        at = end + 1;
    }
    std::ranges::sort(out, {}, &Session::name);
    return out;
}

// ---- How it looks --------------------------------------------------------------------------------------

Look readLook() {
    Look look;
    const std::string base = folder() + "/look";
    const Json json = Json::parse(readAll(base + "/look.json", 1 << 20), nullptr, false);
    if (!json.is_object()) return look;
    if (const auto list = json.find("colours"); list != json.end() && list->is_array())
        for (const Json& one : *list) look.colours.push_back(one.is_number() ? std::clamp(one.get<float>(), 0.0f, 1.0f) : 0.0f);
    if (const auto map = json.find("wallpapers"); map != json.end() && map->is_object())
        for (const auto& [monitor, file] : map->items()) {
            if (!file.is_string()) continue;
            const std::string name = file.get<std::string>();
            // Only files that lie there.
            if (!name.empty() && name.find('/') == std::string::npos) look.wallpapers[monitor] = base + "/" + name;
        }
    return look;
}

bool wantsLook() { return access((folder() + "/look").c_str(), W_OK) == 0; }

void writeLook(const Look& look) {
    if (!wantsLook()) return;
    const std::string base = folder() + "/look";
    std::error_code error;
    std::map<std::string, std::string> copies;  // a picture -> its copy
    Json wallpapers = Json::object();
    for (const auto& [monitor, shown] : look.wallpapers) {
        const std::string& path = shown;
        if (!fs::is_regular_file(path, error)) continue;
        auto& copy = copies[path];
        if (copy.empty()) {
            struct stat info {};
            if (stat(path.c_str(), &info) != 0) continue;
            const std::size_t mark = std::hash<std::string>{}(path + "|" + std::to_string(info.st_mtim.tv_sec) + "|" + std::to_string(info.st_size));
            char name[64];
            std::snprintf(name, sizeof name, "wallpaper-%016zx", mark);
            copy = name + fs::path(path).extension().string();
            const std::string target = base + "/" + copy;
            if (!fs::exists(target, error)) {
                fs::copy_file(path, target + ".tmp", fs::copy_options::overwrite_existing, error);
                if (error) {
                    std::fprintf(stderr, "login screen: could not copy the wallpaper: %s\n", error.message().c_str());
                    copy.clear();
                    continue;
                }
                fs::permissions(target + ".tmp", fs::perms(0644), error);
                fs::rename(target + ".tmp", target, error);
            }
        }
        wallpapers[monitor] = copy;
    }
    const std::string target = base + "/look.json";
    {
        std::ofstream out(target + ".tmp", std::ios::trunc);
        out << Json{{"colours", look.colours}, {"wallpapers", wallpapers}}.dump(1, ' ', false, Json::error_handler_t::replace) << "\n";
        if (!out) return;
    }
    fs::permissions(target + ".tmp", fs::perms(0644), error);
    fs::rename(target + ".tmp", target, error);
    // Those of before go.
    std::vector<fs::path> old;
    for (fs::directory_iterator it(base, error); !error && it != fs::directory_iterator(); it.increment(error)) {
        const std::string name = it->path().filename().string();
        if (name.starts_with("wallpaper-") && std::ranges::none_of(copies, [&](const auto& copy) { return copy.second == name; })) old.push_back(it->path());
    }
    for (const fs::path& path : old) fs::remove(path, error);
}

// ---- The socket -----------------------------------------------------------------------------------------

Connection::~Connection() {
    if (fd_ >= 0) close(fd_);
}

bool Connection::open(const std::string& path) {
    sockaddr_un to{};
    to.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof to.sun_path) return false;
    std::memcpy(to.sun_path, path.c_str(), path.size() + 1);
    fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd_ >= 0 && connect(fd_, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0) {
        fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL) | O_NONBLOCK);
        return true;
    }
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    return false;
}

bool Connection::send(const std::string& json) {
    if (fd_ < 0) return false;
    const auto length = static_cast<std::uint32_t>(json.size());
    std::string message(reinterpret_cast<const char*>(&length), sizeof length);
    message.reserve(sizeof length + json.size());
    message += json;
    // A few hundred bytes to a reader that waits for them: they always fit.
    const ssize_t sent = ::send(fd_, message.data(), message.size(), MSG_NOSIGNAL);
    const bool whole = sent == static_cast<ssize_t>(message.size());
    explicit_bzero(message.data(), message.size());
    return whole;
}

std::vector<std::string> Connection::receive() {
    std::vector<std::string> out;
    if (fd_ < 0) return out;
    char buffer[4096];
    for (;;) {
        const ssize_t n = read(fd_, buffer, sizeof buffer);
        if (n > 0) {
            read_.append(buffer, static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        close(fd_);
        fd_ = -1;
        break;
    }
    std::uint32_t length = 0;
    while (read_.size() >= sizeof length) {
        std::memcpy(&length, read_.data(), sizeof length);
        if (length > (1U << 20)) {
            read_.clear();
            break;
        }
        if (read_.size() < sizeof length + length) break;
        out.push_back(read_.substr(sizeof length, length));
        read_.erase(0, sizeof length + length);
    }
    return out;
}

}  // namespace greeter

// ---- One monitor's surface --------------------------------------------------------------------------------

class Greeter::Surface : public LayerWindow {
public:
    Surface(Greeter& greeter, App& app, wl_output* output, std::string name)
        : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-greeter"), greeter_(greeter), output_(output), name_(std::move(name)) {
        zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                     ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
        zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
        zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
        present_.setTarget(1.0f);
        map();
    }
    wl_output* output() const { return output_; }
    // The keyboard may have gone with another monitor, and a compositor does not always hand it on by itself.
    // Asking anew does it.
    void askForKeyboard() {
        for (const auto how : {ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE}) {
            zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, how);
            wl_surface_commit(surface_);
        }
    }

    bool pointerMoved(float x, float y) override {
        greeter_.awake();
        return LayerWindow::pointerMoved(x, y);
    }
    void pointerButton(bool pressed) override {
        greeter_.awake();
        if (pressed) ui_.press();
        else greeter_.activate(ui_.release());
        requestRedraw();
    }
    void pointerScrolled(int steps) override { greeter_.scrolled(steps); }

private:
    bool advance(float seconds) override {
        present_.step(seconds);
        greeter_.stepShake(std::chrono::steady_clock::now());
        if (backdrop_) fade_ = std::min(1.0f, fade_ + seconds / 0.7f);
        bool moving = !present_.resting() || !greeter_.shake_.resting() || (backdrop_ && fade_ < 1.0f);
        static const char* const buttons[3] = {"suspend", "reboot", "poweroff"};
        for (std::size_t i = 0; i < 3; ++i) {
            arm_[i].setTarget(greeter_.armed_ == buttons[i] ? 1.0f : 0.0f);
            arm_[i].step(seconds);
            moving |= !arm_[i].resting();
        }
        return moving;
    }

    Scene layout(Renderer& renderer) override {
        if (!backdrop_) {
            const auto& all = greeter_.look_.wallpapers;
            auto found = all.find(name_);
            if (found == all.end()) found = all.find("");
            if (found == all.end()) found = all.begin();
            if (found != all.end()) backdrop_ = app_.backdrops().get(found->second, width_, height_);
            if (backdrop_) requestRedraw();
        }
        GreeterState state = greeter_.state();
        state.present = present_.value();
        state.backdrop = backdrop_;
        state.fade = fade_;
        for (std::size_t i = 0; i < 3; ++i) state.armed[i] = arm_[i].value();
        state.measure = [&](const std::string& text, const TextStyle& style) { return renderer.textWidth(text, style); };
        return layoutGreeter(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
    }

    Greeter& greeter_;
    wl_output* output_;
    std::string name_;
    Spring present_{theme::springSpatial};
    std::array<Spring, 3> arm_{Spring{theme::springSpatial}, Spring{theme::springSpatial}, Spring{theme::springSpatial}};
    std::shared_ptr<const Image> backdrop_;
    float fade_ = 0;
};

// ---- The greeter --------------------------------------------------------------------------------------------

Greeter::Greeter(App& app, bool preview) : app_(app), preview_(preview), accounts_(greeter::accounts()), sessions_(greeter::sessions()), look_(preview ? app.lookNow() : greeter::readLook()) {
    if (!preview_) {
        if (!connection_.open(greeter::env("GREETD_SOCK")))
            throw std::runtime_error("greetd cannot be reached (it starts this; to see how it looks: NewShell greeter preview)");
        // Something a greeter before this one left unfinished.
        step_ = Step::Cancelling;
        send(Sent::Cancel, Json{{"type", "cancel_session"}}.dump());
    }
    constexpr std::size_t colours = sizeof(theme::Scheme) / sizeof(float);
    static_assert(sizeof(theme::Scheme) == 21 * sizeof(theme::Color) && sizeof(theme::Color) == 4 * sizeof(float));
    if (look_.colours.size() == colours) {
        theme::Scheme scheme;
        std::memcpy(static_cast<void*>(&scheme), look_.colours.data(), sizeof scheme);
        theme::apply(scheme);
    }
    typed_.reserve(1100);
    recall();
    if (sessions_.empty()) {
        note_ = "No Wayland session is installed";
        bad_ = true;
    }
    shake_.setTarget(0.0f);
    for (const auto& [handle, name] : app_.outputHandles()) addOutput(handle, name);
}

Greeter::~Greeter() {
    wipe();
    for (const auto& [output, power] : power_) zwlr_output_power_v1_destroy(power);
}

PointerTarget* Greeter::targetFor(const wl_surface* surface) const {
    for (const auto& item : surfaces_)
        if (item->surface() == surface) return item.get();
    return nullptr;
}

void Greeter::addOutput(wl_output* output, const std::string& name) {
    surfaces_.push_back(std::make_unique<Surface>(*this, app_, output, name));
}

void Greeter::removeOutput(wl_output* output) {
    std::erase_if(surfaces_, [&](const auto& surface) { return surface->output() == output; });
    if (const auto found = power_.find(output); found != power_.end()) {
        zwlr_output_power_v1_destroy(found->second);
        power_.erase(found);
    }
    if (!surfaces_.empty()) surfaces_.front()->askForKeyboard();
}

void Greeter::redraw() {
    for (auto& surface : surfaces_) surface->requestRedraw();
}

void Greeter::stepShake(std::chrono::steady_clock::time_point now) {
    const float elapsed = std::chrono::duration<float>(now - shakeAt_).count();
    shakeAt_ = now;
    shake_.step(std::min(elapsed, 0.05f) * theme::motionSpeed);
}

void Greeter::wipe() {
    if (!typed_.empty()) explicit_bzero(typed_.data(), typed_.size());
    typed_.clear();
}

// Who logged in last, and with which session, each.
void Greeter::recall() {
    const Json json = Json::parse(greeter::readAll(greeter::folder() + "/state/last.json", 1 << 20), nullptr, false);
    std::string last;
    if (json.is_object()) {
        if (const auto user = json.find("user"); user != json.end() && user->is_string()) last = user->get<std::string>();
        if (const auto map = json.find("sessions"); map != json.end() && map->is_object())
            for (const auto& [login, session] : map->items())
                if (session.is_string()) lastSession_[login] = session.get<std::string>();
    }
    if (preview_ && last.empty()) {
        const passwd* entry = getpwuid(getuid());
        if (entry && entry->pw_name) last = entry->pw_name;
    }
    const auto found = std::ranges::find(accounts_, last, &greeter::Account::login);
    account_ = 0;
    if (found != accounts_.end()) account_ = static_cast<int>(found - accounts_.begin());
    chooseAccount(account_);
}

void Greeter::remember() const {
    if (preview_) return;
    const std::string login = account_ < static_cast<int>(accounts_.size()) ? accounts_[static_cast<std::size_t>(account_)].login : other_;
    auto sessions = lastSession_;
    sessions[login] = sessions_[static_cast<std::size_t>(session_)].id;
    sessions[""] = sessions[login];
    const std::string path = greeter::folder() + "/state/last.json";
    std::ofstream out(path + ".tmp", std::ios::trunc);
    out << Json{{"user", login}, {"sessions", sessions}}.dump(1, ' ', false, Json::error_handler_t::replace) << "\n";
    out.close();
    std::error_code error;
    if (out) fs::rename(path + ".tmp", path, error);
}

void Greeter::chooseAccount(int index) {
    account_ = std::clamp(index, 0, static_cast<int>(accounts_.size()));
    other_.clear();
    const std::string login = account_ < static_cast<int>(accounts_.size()) ? accounts_[static_cast<std::size_t>(account_)].login : "";
    auto last = lastSession_.find(login);
    if (last == lastSession_.end()) last = lastSession_.find("");
    if (last == lastSession_.end()) return;
    const auto found = std::ranges::find(sessions_, last->second, &greeter::Session::id);
    if (found != sessions_.end()) session_ = static_cast<int>(found - sessions_.begin());
}

std::vector<std::string> Greeter::items() const {
    std::vector<std::string> out;
    if (open_ == Open::Sessions)
        for (const auto& session : sessions_) out.push_back(session.name);
    if (open_ == Open::Accounts) {
        for (const auto& account : accounts_) out.push_back(account.name);
        out.push_back("Someone else");
    }
    return out;
}

GreeterState Greeter::state() const {
    GreeterState state;
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char text[64];
    std::strftime(text, sizeof text, "%H", &local);
    state.hours = text;
    std::strftime(text, sizeof text, "%M", &local);
    state.minutes = text;
    std::strftime(text, sizeof text, "%A, %-d %B", &local);
    state.date = text;
    const bool stranger = account_ >= static_cast<int>(accounts_.size());
    if (!stranger) state.user = accounts_[static_cast<std::size_t>(account_)].name;
    else state.user = other_;
    const bool asksName = stranger && other_.empty();
    if (asksName) state.placeholder = "User name";
    else state.placeholder = question_.empty() ? "Password" : question_;
    state.asksName = asksName;
    state.visible = asksName || visible_;
    if (state.visible) state.text = typed_;
    for (const char c : typed_)
        if ((static_cast<unsigned char>(c) & 0xc0) != 0x80) ++state.typed;
    state.note = note_;
    state.bad = bad_;
    if (step_ == Step::Checking && note_.empty()) state.note = "Checking\u2026";
    if (step_ == Step::Starting && !sessions_.empty()) state.note = "Starting " + sessions_[static_cast<std::size_t>(session_)].name + "\u2026";
    state.capsLock = app_.input() && app_.input()->capsLock();
    state.shake = shake_.value();
    state.session = sessions_.empty() ? "None" : sessions_[static_cast<std::size_t>(session_)].name;
    state.preview = preview_;
    state.items = items();
    state.cursor = cursor_;
    state.first = first_;
    state.accountsOpen = open_ == Open::Accounts;
    state.sessionsOpen = open_ == Open::Sessions;
    state.chosen = open_ == Open::Accounts ? account_ : session_;
    return state;
}

// ---- Typing ------------------------------------------------------------------------------------------------------

void Greeter::typed(const KeyPress& press) {
    awake();
    using Kind = KeyPress::Kind;
    if (open_ != Open::None) {
        const int count = static_cast<int>(items().size());
        if (press.kind == Kind::Up) cursor_ = (cursor_ + count - 1) % count;
        else if (press.kind == Kind::Down) cursor_ = (cursor_ + 1) % count;
        else if (press.kind == Kind::Enter) choose(cursor_);
        else if (press.kind == Kind::Tab || press.kind == Kind::Text) open_ = Open::None;
        first_ = std::clamp(first_, cursor_ - greeterRows + 1, cursor_);
        redraw();
        if (press.kind != Kind::Text) return;
    }
    if (step_ == Step::Checking || step_ == Step::Starting) return;
    bool changed = true;
    switch (press.kind) {
        case Kind::Text:
            if (typed_.size() + press.text.size() <= 1024) typed_ += press.text;
            break;
        case Kind::Backspace:
            if (press.ctrl) {
                wipe();
            } else if (!typed_.empty()) {
                std::size_t at = typed_.size() - 1;
                while (at > 0 && (static_cast<unsigned char>(typed_[at]) & 0xc0) == 0x80) --at;
                explicit_bzero(typed_.data() + at, typed_.size() - at);
                typed_.resize(at);
            }
            break;
        case Kind::Enter: submit(); return;
        // Without a mouse: the lists open with the arrows (who) and Tab (which session).
        case Kind::Up:
        case Kind::Down: activate({ControlKind::GreeterAccounts}); return;
        case Kind::Tab: activate({ControlKind::GreeterSessions}); return;
        default: changed = false; break;
    }
    if (!changed) return;
    if (bad_ && !sessions_.empty()) {
        note_.clear();
        bad_ = false;
    }
    redraw();
}

void Greeter::escape() {
    awake();
    if (open_ != Open::None) {
        open_ = Open::None;
    } else if (!typed_.empty()) {
        wipe();
    } else if (step_ == Step::Asked || step_ == Step::Checking) {
        cancel();
    } else if (account_ >= static_cast<int>(accounts_.size()) && !other_.empty()) {
        other_.clear();
    } else if (preview_) {
        done_ = true;
    }
    redraw();
}

void Greeter::activate(const Control& control) {
    if (control.kind != ControlKind::PowerAction) armed_.clear();
    switch (control.kind) {
        case ControlKind::LockSubmit: submit(); break;
        case ControlKind::GreeterAccounts:
        case ControlKind::GreeterSessions: {
            const Open wanted = control.kind == ControlKind::GreeterAccounts ? Open::Accounts : Open::Sessions;
            if (step_ == Step::Checking || step_ == Step::Starting || (wanted == Open::Sessions && sessions_.empty())) break;
            open_ = open_ == wanted ? Open::None : wanted;
            cursor_ = wanted == Open::Accounts ? account_ : session_;
            first_ = std::clamp(cursor_ - greeterRows / 2, 0, std::max(0, static_cast<int>(items().size()) - greeterRows));
            break;
        }
        case ControlKind::GreeterItem: choose(std::atoi(control.id.c_str())); break;
        case ControlKind::PowerAction:
            // Nothing here needs a password, so the first click only asks.
            if (armed_ != control.id) {
                armed_ = control.id;
                armedAt_ = std::chrono::steady_clock::now();
                break;
            }
            armed_.clear();
            if (preview_) break;
            if (control.id == "suspend") sys::suspend();
            else if (control.id == "reboot") sys::reboot();
            else if (control.id == "poweroff") sys::powerOff();
            break;
        default: open_ = Open::None; break;
    }
    redraw();
}

void Greeter::choose(int item) {
    if (item < 0 || item >= static_cast<int>(items().size())) return;
    if (open_ == Open::Sessions) {
        session_ = item;
    } else if (open_ == Open::Accounts) {
        if (item != account_ || item == static_cast<int>(accounts_.size())) {
            wipe();
            if (step_ == Step::Asked) cancel();
            note_.clear();
            bad_ = false;
            chooseAccount(item);
        }
    }
    open_ = Open::None;
    redraw();
}

void Greeter::scrolled(int steps) {
    awake();
    if (open_ == Open::None) return;
    first_ = std::clamp(first_ + steps, 0, std::max(0, static_cast<int>(items().size()) - greeterRows));
    redraw();
}

// ---- Logging in -----------------------------------------------------------------------------------------------------

void Greeter::submit() {
    open_ = Open::None;
    if (sessions_.empty() || step_ == Step::Checking || step_ == Step::Starting) return;
    if (account_ >= static_cast<int>(accounts_.size()) && other_.empty()) {
        other_ = typed_;
        wipe();
        redraw();
        return;
    }
    note_.clear();
    bad_ = false;
    if (step_ == Step::Asked) {
        answer(&typed_);
        wipe();
    } else {
        // An empty field is fine: some accounts ask for a finger or a key first, or for nothing.
        pending_ = !typed_.empty();
        if (step_ == Step::Cancelling) again_ = true;
        else begin();
    }
    redraw();
}

void Greeter::begin() {
    again_ = false;
    question_.clear();
    visible_ = false;
    step_ = Step::Checking;
    if (preview_) {
        pretend_ = std::chrono::steady_clock::now() + 900ms;
        return;
    }
    const std::string login = account_ < static_cast<int>(accounts_.size()) ? accounts_[static_cast<std::size_t>(account_)].login : other_;
    send(Sent::Login, Json{{"type", "create_session"}, {"username", login}}.dump(-1, ' ', false, Json::error_handler_t::replace));
}

void Greeter::answer(const std::string* text) {
    step_ = Step::Checking;
    question_.clear();
    visible_ = false;
    if (!text) {
        send(Sent::Login, Json{{"type", "post_auth_message_response"}}.dump());
        return;
    }
    Json json = {{"type", "post_auth_message_response"}, {"response", *text}};
    std::string message = json.dump(-1, ' ', false, Json::error_handler_t::replace);
    send(Sent::Login, message);
    explicit_bzero(message.data(), message.size());
    auto& kept = json["response"].get_ref<std::string&>();
    explicit_bzero(kept.data(), kept.size());
}

void Greeter::start() {
    const greeter::Session& session = sessions_[static_cast<std::size_t>(session_)];
    std::string desktops;
    for (const std::string& name : session.desktops) desktops += (desktops.empty() ? "" : ":") + name;
    step_ = Step::Starting;
    note_.clear();
    send(Sent::Start, Json{{"type", "start_session"},
                          {"cmd", {session.command}},
                          {"env", {"XDG_SESSION_TYPE=wayland", "XDG_CURRENT_DESKTOP=" + desktops, "XDG_SESSION_DESKTOP=" + session.desktops.front(),
                                   "DESKTOP_SESSION=" + session.id}}}
                         .dump(-1, ' ', false, Json::error_handler_t::replace));
}

void Greeter::cancel() {
    question_.clear();
    visible_ = pending_ = again_ = false;
    if (preview_) {
        pretend_.reset();
        step_ = Step::Idle;
        return;
    }
    if (step_ == Step::Checking) note_ = "Stopping\u2026";
    step_ = Step::Cancelling;
    send(Sent::Cancel, Json{{"type", "cancel_session"}}.dump());
}

void Greeter::wrong(const std::string& why) {
    wipe();
    pending_ = false;
    note_ = why;
    bad_ = true;
    shakeAt_ = std::chrono::steady_clock::now();
    shake_.jump(34.0f);
    shake_.setTarget(0.0f);
}

void Greeter::send(Sent what, const std::string& json) {
    sent_.push_back(what);
    if (!connection_.send(json)) throw std::runtime_error("greetd does not listen any more");
}

void Greeter::reply(const std::string& text) {
    const Json json = Json::parse(text, nullptr, false);
    const auto word = [&](const char* key) {
        const auto it = json.is_object() ? json.find(key) : json.end();
        return json.is_object() && it != json.end() && it->is_string() ? it->get<std::string>() : std::string();
    };
    const std::string type = word("type");
    if (sent_.empty()) return;
    const Sent asked = sent_.front();
    sent_.pop_front();
    if (step_ == Step::Cancelling) {
        // It answers in turn: until the last word came, this is about the old try.
        if (asked != Sent::Cancel || !sent_.empty()) return;
        step_ = Step::Idle;
        if (note_ == "Stopping\u2026") note_.clear();
        if (again_) begin();
        return;
    }
    if (type == "success") {
        if (asked == Sent::Start) {
            remember();
            started_ = done_ = true;
        } else {
            start();
        }
    } else if (type == "auth_message") {
        std::string question = word("auth_message");
        while (question.ends_with(' ') || question.ends_with(':') || question.ends_with('\n')) question.pop_back();
        const std::string kind = word("auth_message_type");
        if (kind == "info" || kind == "error") {
            note_ = question;
            bad_ = kind == "error";
            answer(nullptr);
        } else if (kind == "secret" && pending_) {
            pending_ = false;
            answer(&typed_);
            wipe();
        } else {
            // More than the password: a code, a new password, or nothing was typed yet.
            step_ = Step::Asked;
            question_ = question.empty() ? "Answer" : question;
            visible_ = kind == "visible";
            pending_ = false;
            wipe();
        }
    } else if (type == "error") {
        const bool refused = word("error_type") == "auth_error";
        std::string why = word("description");
        std::fprintf(stderr, "login: %s\n", why.c_str());
        if (why.size() > 90) why = why.substr(0, 90);
        const bool starting = asked == Sent::Start;
        step_ = Step::Idle;
        wrong(refused ? "That did not work. Try again" : starting ? "The session could not start: " + why : why.empty() ? "Something went wrong" : why);
        cancel();
    }
}

void Greeter::process() {
    for (const std::string& message : connection_.receive()) reply(message);
    if (!preview_ && connection_.closed() && !done_) throw std::runtime_error("greetd has gone away");
    redraw();
}

// ---- Time --------------------------------------------------------------------------------------------------------------

namespace {
constexpr auto darkAfter = std::chrono::minutes(10);
}

int Greeter::timeout() const {
    const auto now = std::chrono::steady_clock::now();
    std::optional<std::chrono::steady_clock::time_point> next;
    const auto at = [&](std::chrono::steady_clock::time_point when) { next = next ? std::min(*next, when) : when; };
    if (pretend_) at(*pretend_);
    if (!armed_.empty()) at(armedAt_ + 3500ms);
    if (!dark_ && app_.outputPower()) at(used_ + darkAfter);
    if (!next) return -1;
    return static_cast<int>(std::max<std::int64_t>(0, std::chrono::ceil<std::chrono::milliseconds>(*next - now).count()));
}

void Greeter::tick() {
    const auto now = std::chrono::steady_clock::now();
    if (!armed_.empty() && now - armedAt_ >= 3500ms) {
        armed_.clear();
        redraw();
    }
    if (pretend_ && now >= *pretend_) {
        if (step_ == Step::Starting) {
            pretend_.reset();
            done_ = true;
        } else if (typed_ == "wrong") {
            pretend_.reset();
            step_ = Step::Idle;
            wrong("That did not work. Try again");
        } else {
            wipe();
            step_ = Step::Starting;
            pretend_ = now + 1500ms;
        }
        redraw();
    }
    if (!dark_ && !preview_ && app_.outputPower() && now - used_ >= darkAfter) screens(false);
}

// The screens go off when nobody is there, and come on with the mouse or a key.
void Greeter::awake() {
    used_ = std::chrono::steady_clock::now();
    if (dark_) screens(true);
}

void Greeter::screens(bool on) {
    dark_ = !on;
    if (!app_.outputPower()) return;
    static const zwlr_output_power_v1_listener listener = {
        .mode = [](void*, zwlr_output_power_v1*, std::uint32_t) {},
        .failed = [](void*, zwlr_output_power_v1*) {},
    };
    for (const auto& [handle, name] : app_.outputHandles()) {
        auto& power = power_[handle];
        if (!power) {
            power = zwlr_output_power_manager_v1_get_output_power(app_.outputPower(), handle);
            zwlr_output_power_v1_add_listener(power, &listener, nullptr);
        }
        zwlr_output_power_v1_set_mode(power, on ? ZWLR_OUTPUT_POWER_V1_MODE_ON : ZWLR_OUTPUT_POWER_V1_MODE_OFF);
    }
    app_.flushDisplay();
}
