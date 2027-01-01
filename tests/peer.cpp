// Plays two parts on the message bus that the shell talks to: a music player, and polkit. Reads lines: "play <title>" puts
// another song on, "stop" takes the player away, "ask" wants a password. Says what it hears: "player next", "answer yes".
#include <poll.h>
#include <pwd.h>
#include <unistd.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>

#include <systemd/sd-bus.h>

namespace {

sd_bus* bus = nullptr;
std::string title, status = "Paused", agent, agentPath;
constexpr const char* playerPath = "/org/mpris/MediaPlayer2";
constexpr const char* playerInterface = "org.mpris.MediaPlayer2.Player";

void say(const std::string& words) {
    std::puts(words.c_str());
    std::fflush(stdout);
}
void changed(const char* property) { sd_bus_emit_properties_changed(bus, playerPath, playerInterface, property, nullptr); }

int onCommand(sd_bus_message* call, void*, sd_bus_error*) {
    const std::string what = sd_bus_message_get_member(call);
    say("player " + what);
    if (what == "PlayPause") {
        status = status == "Playing" ? "Paused" : "Playing";
        changed("PlaybackStatus");
    }
    return sd_bus_reply_method_return(call, "");
}
int text(sd_bus*, const char*, const char*, const char* property, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "s", std::string(property) == "Identity" ? "Test Player" : status.c_str());
}
int yes(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "b", 1);
}
int position(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "x", std::int64_t{30'000'000});
}
int metadata(sd_bus*, const char*, const char*, const char*, sd_bus_message* reply, void*, sd_bus_error*) {
    return sd_bus_message_append(reply, "a{sv}", 4, "xesam:title", "s", title.c_str(), "xesam:artist", "as", 1, "Somebody",
                                 "xesam:album", "s", "An Album", "mpris:length", "x", std::int64_t{200'000'000});
}

const sd_bus_vtable rootTable[] = {SD_BUS_VTABLE_START(0), SD_BUS_PROPERTY("Identity", "s", text, 0, 0), SD_BUS_VTABLE_END};
const sd_bus_vtable playerTable[] = {
    SD_BUS_VTABLE_START(0),
    SD_BUS_METHOD("Next", "", "", onCommand, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("Previous", "", "", onCommand, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_METHOD("PlayPause", "", "", onCommand, SD_BUS_VTABLE_UNPRIVILEGED),
    SD_BUS_PROPERTY("PlaybackStatus", "s", text, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("Metadata", "a{sv}", metadata, 0, SD_BUS_VTABLE_PROPERTY_EMITS_CHANGE),
    SD_BUS_PROPERTY("Position", "x", position, 0, 0),
    SD_BUS_PROPERTY("CanGoNext", "b", yes, 0, 0),
    SD_BUS_PROPERTY("CanGoPrevious", "b", yes, 0, 0),
    SD_BUS_PROPERTY("CanPlay", "b", yes, 0, 0),
    SD_BUS_PROPERTY("CanPause", "b", yes, 0, 0),
    SD_BUS_PROPERTY("CanSeek", "b", yes, 0, 0),
    SD_BUS_VTABLE_END};

int onRegister(sd_bus_message* call, void*, sd_bus_error*) {
    const char *locale = nullptr, *path = nullptr;
    if (sd_bus_message_skip(call, "(sa{sv})") < 0 || sd_bus_message_read(call, "ss", &locale, &path) < 0) return -EINVAL;
    agent = sd_bus_message_get_sender(call);
    agentPath = path;
    say("agent registered");
    return sd_bus_reply_method_return(call, "");
}
const sd_bus_vtable polkitTable[] = {SD_BUS_VTABLE_START(0),
                                     SD_BUS_METHOD("RegisterAuthenticationAgent", "(sa{sv})ss", "", onRegister, SD_BUS_VTABLE_UNPRIVILEGED),
                                     SD_BUS_VTABLE_END};

int onAnswer(sd_bus_message* reply, void*, sd_bus_error*) {
    say(sd_bus_message_is_method_error(reply, nullptr) ? "answer no" : "answer yes");
    return 0;
}

void heard(const std::string& line) {
    if (line.starts_with("play ")) {
        const bool first = title.empty();
        title = line.substr(5);
        if (first) sd_bus_request_name(bus, "org.mpris.MediaPlayer2.test", 0);
        else changed("Metadata");
    } else if (line == "stop") {
        sd_bus_release_name(bus, "org.mpris.MediaPlayer2.test");
        title.clear();
    } else if (line == "ask" && !agent.empty()) {
        static int asked = 0;
        const std::string cookie = "cookie" + std::to_string(++asked);
        sd_bus_call_method_async(bus, nullptr, agent.c_str(), agentPath.c_str(), "org.freedesktop.PolicyKit1.AuthenticationAgent",
                                 "BeginAuthentication", onAnswer, nullptr, "sssa{ss}sa(sa{sv})", "org.example.test",
                                 "Authentication is needed to test this", "", 1, "command_line", "/usr/bin/true", cookie.c_str(), 1,
                                 "unix-user", 1, "uid", "u", static_cast<std::uint32_t>(getuid()));
    }
}

}  // namespace

int main() {
    if (sd_bus_open_user(&bus) < 0) return 1;
    sd_bus_add_object_vtable(bus, nullptr, playerPath, "org.mpris.MediaPlayer2", rootTable, nullptr);
    sd_bus_add_object_vtable(bus, nullptr, playerPath, playerInterface, playerTable, nullptr);
    sd_bus_add_object_vtable(bus, nullptr, "/org/freedesktop/PolicyKit1/Authority", "org.freedesktop.PolicyKit1.Authority", polkitTable, nullptr);
    if (sd_bus_request_name(bus, "org.freedesktop.PolicyKit1", 0) < 0) return 1;
    say("ready");
    std::string pending;
    for (;;) {
        while (sd_bus_process(bus, nullptr) > 0) {}
        sd_bus_flush(bus);
        pollfd waits[] = {{sd_bus_get_fd(bus), static_cast<short>(sd_bus_get_events(bus)), 0}, {STDIN_FILENO, POLLIN, 0}};
        if (poll(waits, 2, 1000) < 0) return 1;
        if (!waits[1].revents) continue;
        char chunk[256];
        const ssize_t got = read(STDIN_FILENO, chunk, sizeof chunk);
        if (got <= 0) return 0;
        pending.append(chunk, static_cast<std::size_t>(got));
        for (std::size_t end; (end = pending.find('\n')) != std::string::npos; pending.erase(0, end + 1)) heard(pending.substr(0, end));
    }
}
