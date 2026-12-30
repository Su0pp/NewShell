#include "polkit.hpp"

#include <fcntl.h>
#include <pwd.h>
#include <signal.h>
#include <spawn.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <systemd/sd-login.h>
#include <unistd.h>

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

#include "dbus.hpp"

extern char** environ;

namespace {

constexpr const char* service = "org.freedesktop.PolicyKit1";
constexpr const char* authorityPath = "/org/freedesktop/PolicyKit1/Authority";
constexpr const char* authorityInterface = "org.freedesktop.PolicyKit1.Authority";
constexpr const char* agentPath = "/org/newshell/PolicyKit1/AuthenticationAgent";
constexpr const char* agentInterface = "org.freedesktop.PolicyKit1.AuthenticationAgent";
constexpr const char* cancelled = "org.freedesktop.PolicyKit1.Error.Cancelled";
constexpr const char* helperSocket = "/run/polkit/agent-helper.socket";

std::string nameOf(uid_t uid) {
    const passwd* entry = getpwuid(uid);
    return entry && entry->pw_name ? entry->pw_name : "";
}

// Which login session is ours. A shell started as a user service belongs to none, so then it is
// the user's graphical one.
std::string sessionId() {
    char* found = nullptr;
    std::string id;
    if (sd_pid_get_session(0, &found) >= 0 || sd_uid_get_display(getuid(), &found) >= 0) id = found;
    std::free(found);
    if (id.empty())
        if (const char* named = std::getenv("XDG_SESSION_ID")) id = named;
    return id;
}

// The helper escapes line breaks and the like the way C does.
std::string unescaped(std::string_view in) {
    std::string out;
    for (std::size_t i = 0; i < in.size(); ++i) {
        if (in[i] != '\\' || i + 1 == in.size()) {
            out += in[i];
            continue;
        }
        const char c = in[++i];
        if (c >= '0' && c <= '7') {
            int value = 0;
            std::size_t digits = 0;
            while (digits < 3 && i + digits < in.size() && in[i + digits] >= '0' && in[i + digits] <= '7')
                value = value * 8 + (in[i + digits++] - '0');
            i += digits - 1;
            out += static_cast<char>(value);
        } else {
            out += c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c;
        }
    }
    while (!out.empty() && (out.back() == '\n' || out.back() == ' ')) out.pop_back();
    return out;
}

void sendAll(int fd, const std::string& text) {
    std::size_t done = 0;
    while (done < text.size()) {
        // A helper that is gone must not end the shell with SIGPIPE; sockets and pipes differ here.
        ssize_t n = send(fd, text.data() + done, text.size() - done, MSG_NOSIGNAL);
        if (n < 0 && errno == ENOTSOCK) n = write(fd, text.data() + done, text.size() - done);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0) return;
        done += static_cast<std::size_t>(n);
    }
}

}  // namespace

const sd_bus_vtable Polkit::vtable_[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("BeginAuthentication", "sssa{ss}sa(sa{sv})", "", onBegin, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("CancelAuthentication", "s", "", onCancel, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_VTABLE_END};

std::unique_ptr<Polkit> Polkit::connect() {
    std::unique_ptr<Polkit> agent(new Polkit());
    agent->session_ = sessionId();
    if (agent->session_.empty()) {
        std::fprintf(stderr, "password prompts unavailable: this is not a login session\n");
        return nullptr;
    }
    if (sd_bus_open_system(&agent->bus_) < 0 ||
        sd_bus_add_object_vtable(agent->bus_, nullptr, agentPath, agentInterface, vtable_, agent.get()) < 0 ||
        // When polkit starts, or starts again, it knows of no agent.
        sd_bus_add_match(agent->bus_, nullptr,
                         "type='signal',sender='org.freedesktop.DBus',interface='org.freedesktop.DBus',"
                         "member='NameOwnerChanged',arg0='org.freedesktop.PolicyKit1'",
                         onOwner, agent.get()) < 0) {
        std::fprintf(stderr, "password prompts unavailable: no system bus\n");
        return nullptr;
    }
    agent->registerAgent();
    return agent;
}

Polkit::~Polkit() {
    stopHelper();
    for (Request& request : requests_) sd_bus_message_unref(request.call);
    sd_bus_flush_close_unref(bus_);
}

int Polkit::timeout() const {
    const int bus = dbus::timeout(bus_);
    // A helper that has been let go is collected soon.
    if (children_.empty() || helperOut_ >= 0) return bus;
    return bus < 0 ? 500 : std::min(bus, 500);
}

void Polkit::registerAgent() {
    const char* locale = std::getenv("LC_ALL");
    if (!locale || !*locale) locale = std::getenv("LC_MESSAGES");
    if (!locale || !*locale) locale = std::getenv("LANG");
    sd_bus_call_method_async(bus_, nullptr, service, authorityPath, authorityInterface, "RegisterAuthenticationAgent",
                             onRegistered, this, "(sa{sv})ss", "unix-session", 1, "session-id", "s",
                             session_.c_str(), locale && *locale ? locale : "C", agentPath);
}

int Polkit::onRegistered(sd_bus_message* reply, void* data, sd_bus_error*) {
    auto& agent = *static_cast<Polkit*>(data);
    if (sd_bus_message_is_method_error(reply, nullptr)) {
        const sd_bus_error* error = sd_bus_message_get_error(reply);
        std::fprintf(stderr, "password prompts: polkit did not take this agent: %s\n",
                     error && error->message ? error->message : "no reason given");
        return 0;
    }
    const char* sender = sd_bus_message_get_sender(reply);
    agent.owner_ = sender ? sender : "";
    std::fprintf(stderr, "password prompts: ready (session %s)\n", agent.session_.c_str());
    return 0;
}

int Polkit::onOwner(sd_bus_message* signal, void* data, sd_bus_error*) {
    auto& agent = *static_cast<Polkit*>(data);
    const char *name = nullptr, *before = nullptr, *now = nullptr;
    if (sd_bus_message_read(signal, "sss", &name, &before, &now) < 0) return 0;
    if (agent.owner_ == now && *now) return 0;
    // What the old one asked is void.
    agent.stopHelper();
    for (Request& request : agent.requests_) sd_bus_message_unref(request.call);
    if (!agent.requests_.empty()) agent.changed_ = true;
    agent.requests_.clear();
    agent.owner_.clear();
    if (*now) agent.registerAgent();
    return 0;
}

int Polkit::onBegin(sd_bus_message* call, void* data, sd_bus_error* error) {
    auto& agent = *static_cast<Polkit*>(data);
    const char* sender = sd_bus_message_get_sender(call);
    if (!sender || agent.owner_ != sender)
        return sd_bus_error_set(error, SD_BUS_ERROR_ACCESS_DENIED, "Only polkit may ask");
    Request request;
    const char *action = nullptr, *message = nullptr, *icon = nullptr, *cookie = nullptr;
    int result = sd_bus_message_read(call, "sss", &action, &message, &icon);
    if (result < 0) return result;
    request.action = dbus::clipped(action, 120);
    request.message = dbus::clipped(message, 600);
    request.icon = icon;
    if ((result = sd_bus_message_enter_container(call, 'a', "{ss}")) < 0) return result;
    while ((result = sd_bus_message_enter_container(call, 'e', "ss")) > 0) {
        const char *key = nullptr, *value = nullptr;
        if ((result = sd_bus_message_read(call, "ss", &key, &value)) < 0) return result;
        if (std::string_view(key) == "command_line") request.command = dbus::clipped(value, 400);
        sd_bus_message_exit_container(call);
    }
    sd_bus_message_exit_container(call);
    if ((result = sd_bus_message_read(call, "s", &cookie)) < 0) return result;
    request.cookie = cookie;
    if (request.cookie.find('\n') != std::string::npos)
        return sd_bus_error_set(error, SD_BUS_ERROR_INVALID_ARGS, "Bad cookie");
    if ((result = sd_bus_message_enter_container(call, 'a', "(sa{sv})")) < 0) return result;
    while ((result = sd_bus_message_enter_container(call, 'r', "sa{sv}")) > 0) {
        const char* kind = nullptr;
        if ((result = sd_bus_message_read(call, "s", &kind)) < 0) return result;
        const bool user = std::string_view(kind) == "unix-user";
        dbus::readDictionary(call, [&](std::string_view key) {
            const dbus::Value value = dbus::readVariant(call);
            if (!user || key != "uid" || !value.isNumber) return;
            const auto uid = static_cast<uid_t>(value.number);
            if (std::string name = nameOf(uid); !name.empty()) request.users.push_back({uid, std::move(name)});
        });
        sd_bus_message_exit_container(call);
    }
    sd_bus_message_exit_container(call);
    if (request.users.empty())
        return sd_bus_error_set(error, "org.freedesktop.PolicyKit1.Error.Failed", "Nobody here can answer this");
    // The user themself if they may, else the first one named (root, usually).
    for (std::size_t i = 0; i < request.users.size(); ++i)
        if (request.users[i].uid == getuid()) request.user = i;
    request.call = sd_bus_message_ref(call);
    std::fprintf(stderr, "password prompt: %s\n", request.action.c_str());
    agent.requests_.push_back(std::move(request));
    if (agent.requests_.size() == 1) agent.startHelper();
    agent.changed_ = true;
    return 1;  // answered later
}

int Polkit::onCancel(sd_bus_message* call, void* data, sd_bus_error* error) {
    auto& agent = *static_cast<Polkit*>(data);
    const char* sender = sd_bus_message_get_sender(call);
    if (!sender || agent.owner_ != sender)
        return sd_bus_error_set(error, SD_BUS_ERROR_ACCESS_DENIED, "Only polkit may ask");
    const char* cookie = nullptr;
    if (const int result = sd_bus_message_read(call, "s", &cookie); result < 0) return result;
    const auto found = std::ranges::find_if(agent.requests_, [&](const Request& r) { return r.cookie == cookie; });
    if (found == agent.requests_.begin() && !agent.requests_.empty()) {
        agent.finish(false);
    } else if (found != agent.requests_.end()) {
        sd_bus_reply_method_errorf(found->call, cancelled, "Cancelled");
        sd_bus_message_unref(found->call);
        agent.requests_.erase(found);
    }
    agent.changed_ = true;
    return sd_bus_reply_method_return(call, "");
}

bool Polkit::process() {
    reap();
    while (bus_) {
        const int result = sd_bus_process(bus_, nullptr);
        if (result == 0) break;
        if (result < 0) {
            std::fprintf(stderr, "lost the system bus (password prompts): %s\n", std::strerror(-result));
            stopHelper();
            for (Request& request : requests_) sd_bus_message_unref(request.call);
            requests_.clear();
            bus_ = sd_bus_close_unref(bus_);
            return true;
        }
    }
    return std::exchange(changed_, false);
}

// ---- The helper ---------------------------------------------------------------------------

// Newer polkit has it behind a socket, started by systemd; older ones install it setuid root.
void Polkit::startHelper() {
    stopHelper();
    Request& request = requests_.front();
    request.state = Request::State::Starting;
    request.prompt.clear();
    request.info.clear();
    answered_ = false;
    const std::string& user = request.users[request.user].name;
    const char* wanted = std::getenv("NEWSHELL_POLKIT_HELPER");  // for tests
    if (!wanted) {
        const int fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
        sockaddr_un address{};
        address.sun_family = AF_UNIX;
        std::strncpy(address.sun_path, helperSocket, sizeof address.sun_path - 1);
        if (fd >= 0 && ::connect(fd, reinterpret_cast<const sockaddr*>(&address), sizeof address) == 0) {
            helperIn_ = helperOut_ = fd;
            sendAll(fd, user + "\n" + request.cookie + "\n");
        } else if (fd >= 0) {
            close(fd);
        }
    }
    if (helperOut_ < 0) {
        const char* program = wanted;
        for (const char* path : {"/run/wrappers/bin/polkit-agent-helper-1",  // NixOS
                                 "/usr/lib/polkit-1/polkit-agent-helper-1", "/usr/libexec/polkit-agent-helper-1",
                                 "/usr/lib/policykit-1/polkit-agent-helper-1"})
            if (!program && access(path, X_OK) == 0) program = path;
        int in[2] = {-1, -1}, out[2] = {-1, -1};
        pid_t pid = -1;
        if (program && pipe2(in, O_CLOEXEC) == 0 && pipe2(out, O_CLOEXEC) == 0) {
            posix_spawn_file_actions_t actions;
            posix_spawn_file_actions_init(&actions);
            posix_spawn_file_actions_adddup2(&actions, in[0], 0);
            posix_spawn_file_actions_adddup2(&actions, out[1], 1);
            // The signals the shell blocks or ignores are as usual in the helper.
            posix_spawnattr_t attributes;
            posix_spawnattr_init(&attributes);
            sigset_t none, usual;
            sigemptyset(&none);
            sigemptyset(&usual);
            sigaddset(&usual, SIGPIPE);
            posix_spawnattr_setsigmask(&attributes, &none);
            posix_spawnattr_setsigdefault(&attributes, &usual);
            posix_spawnattr_setflags(&attributes, POSIX_SPAWN_SETSIGMASK | POSIX_SPAWN_SETSIGDEF);
            char* arguments[] = {const_cast<char*>(program), const_cast<char*>(user.c_str()), nullptr};
            if (posix_spawn(&pid, program, &actions, &attributes, arguments, environ) != 0) pid = -1;
            posix_spawn_file_actions_destroy(&actions);
            posix_spawnattr_destroy(&attributes);
        }
        if (in[0] >= 0) close(in[0]);
        if (out[1] >= 0) close(out[1]);
        if (pid > 0) {
            children_.push_back(pid);
            helperIn_ = in[1];
            helperOut_ = out[0];
            sendAll(helperIn_, request.cookie + "\n");
        } else {
            if (in[1] >= 0) close(in[1]);
            if (out[0] >= 0) close(out[0]);
            request.state = Request::State::Stopped;
            request.error = "Could not start polkit's helper";
            std::fprintf(stderr, "password prompt: polkit-agent-helper-1 was not found or did not start\n");
        }
    }
    if (helperOut_ >= 0) fcntl(helperOut_, F_SETFL, fcntl(helperOut_, F_GETFL) | O_NONBLOCK);
    changed_ = true;
}

void Polkit::stopHelper() {
    // It runs as root and cannot be killed from here; it ends when its input closes.
    if (helperIn_ >= 0 && helperIn_ != helperOut_) close(helperIn_);
    if (helperOut_ >= 0) close(helperOut_);
    helperIn_ = helperOut_ = -1;
    if (!buffer_.empty()) explicit_bzero(buffer_.data(), buffer_.size());
    buffer_.clear();
}

void Polkit::reap() {
    std::erase_if(children_, [](pid_t pid) { return waitpid(pid, nullptr, WNOHANG) != 0; });
}

bool Polkit::readHelper() {
    char chunk[1024];
    while (helperOut_ >= 0) {
        const ssize_t n = read(helperOut_, chunk, sizeof chunk);
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && errno == EAGAIN) break;
        if (n <= 0) {
            helperEnded(false);
            break;
        }
        buffer_.append(chunk, static_cast<std::size_t>(n));
        if (buffer_.size() > 65536) {
            helperEnded(false);
            break;
        }
        for (std::size_t end; (end = buffer_.find('\n')) != std::string::npos;) {
            const std::string text = unescaped(std::string_view(buffer_).substr(0, end));
            buffer_.erase(0, end + 1);
            if (!line(text)) return true;
        }
    }
    return true;
}

bool Polkit::line(const std::string& text) {
    if (requests_.empty()) return false;
    Request& request = requests_.front();
    const auto after = [&](std::string_view word) {
        return text.size() > word.size() ? text.substr(word.size()) : std::string{};
    };
    if (text.starts_with("PAM_PROMPT_ECHO_OFF") || text.starts_with("PAM_PROMPT_ECHO_ON")) {
        request.visible = text.starts_with("PAM_PROMPT_ECHO_ON");
        request.prompt = after(request.visible ? "PAM_PROMPT_ECHO_ON " : "PAM_PROMPT_ECHO_OFF ");
        request.state = Request::State::Asking;
    } else if (text.starts_with("PAM_ERROR_MSG")) {
        request.error = after("PAM_ERROR_MSG ");
    } else if (text.starts_with("PAM_TEXT_INFO")) {
        request.info = after("PAM_TEXT_INFO ");
    } else if (text.starts_with("SUCCESS")) {
        helperEnded(true);
        return false;
    } else {
        helperEnded(false);  // FAILURE, or something that is not the protocol
        return false;
    }
    return true;
}

void Polkit::helperEnded(bool success) {
    stopHelper();
    if (requests_.empty()) return;
    if (success) {
        finish(true);
        return;
    }
    Request& request = requests_.front();
    if (!answered_) {
        // It gave up without a question (a locked account, say): starting it again by itself could go on
        // for ever.
        request.state = Request::State::Stopped;
        if (request.error.empty()) request.error = request.info.empty() ? "Authentication failed" : request.info;
        return;
    }
    ++request.failures;
    // PAM's own words, when it had some, say more.
    const std::string said = !request.error.empty() ? request.error : request.info;
    startHelper();
    if (request.state != Request::State::Stopped) request.error = said.empty() ? "Wrong password" : said;
}

void Polkit::respond(std::string& answer) {
    if (!requests_.empty() && requests_.front().state == Request::State::Asking && helperIn_ >= 0) {
        Request& request = requests_.front();
        // One line is one answer.
        if (const std::size_t end = answer.find('\n'); end != std::string::npos) answer.resize(end);
        answer += '\n';
        sendAll(helperIn_, answer);
        answered_ = true;
        request.state = Request::State::Checking;
        request.error.clear();
        request.info.clear();
    }
    if (!answer.empty()) explicit_bzero(answer.data(), answer.size());
    answer.clear();
}

void Polkit::retry() {
    if (requests_.empty() || requests_.front().state != Request::State::Stopped) return;
    requests_.front().error.clear();
    startHelper();
}

void Polkit::nextUser() {
    if (requests_.empty() || requests_.front().users.size() < 2) return;
    Request& request = requests_.front();
    request.user = (request.user + 1) % request.users.size();
    request.error.clear();
    startHelper();
}

void Polkit::cancel() {
    if (!requests_.empty()) finish(false);
}

void Polkit::finish(bool success) {
    stopHelper();
    Request request = std::move(requests_.front());
    requests_.pop_front();
    if (success) {
        sd_bus_reply_method_return(request.call, "");
    } else {
        sd_bus_reply_method_errorf(request.call, cancelled, "The prompt was closed");
    }
    sd_bus_message_unref(request.call);
    if (bus_) sd_bus_flush(bus_);
    std::fprintf(stderr, "password prompt: %s\n", success ? "done" : "cancelled");
    changed_ = true;
    if (!requests_.empty()) startHelper();
}
