#pragma once

#include <systemd/sd-bus.h>
#include <time.h>

#include <algorithm>
#include <climits>
#include <cstdint>
#include <string>
#include <string_view>

// Helpers for reading D-Bus messages with sd-bus.
namespace dbus {

constexpr const char* busName = "org.freedesktop.DBus";
constexpr const char* busPath = "/org/freedesktop/DBus";
constexpr const char* properties = "org.freedesktop.DBus.Properties";

// Keeps absurdly long text from slowing down layout. Cuts between characters,
// never inside one.
inline std::string clipped(std::string text, std::size_t limit = 300) {
    if (text.size() <= limit) return text;
    std::size_t end = limit;
    while (end > 0 && (static_cast<unsigned char>(text[end]) & 0xc0) == 0x80) --end;
    text.resize(end);
    return text + "\u2026";
}

// A D-Bus value of any of the basic types. Programs disagree about the exact
// types, so numbers and strings are accepted loosely.
struct Value {
    std::string text;  // strings and object paths; string lists joined
    double number = 0;
    bool isText = false;
    bool isNumber = false;
};

// Reads a variant holding a basic type or string list; skips anything else.
inline Value readVariant(sd_bus_message* message) {
    Value value;
    char type = 0;
    const char* contents = nullptr;
    if (sd_bus_message_peek_type(message, &type, &contents) <= 0 || type != 'v') return value;
    const std::string signature = contents;
    if (sd_bus_message_enter_container(message, 'v', signature.c_str()) < 0) return value;

    const auto number = [&](auto raw) {
        if (sd_bus_message_read_basic(message, signature[0], &raw) > 0) {
            value.number = static_cast<double>(raw);
            value.isNumber = true;
        }
    };
    if (signature == "s" || signature == "o") {
        const char* text = nullptr;
        if (sd_bus_message_read_basic(message, signature[0], &text) > 0) {
            value.text = text;
            value.isText = true;
        }
    } else if (signature == "as") {
        if (sd_bus_message_enter_container(message, 'a', "s") >= 0) {
            const char* item = nullptr;
            while (sd_bus_message_read_basic(message, 's', &item) > 0) {
                if (!*item) continue;
                if (!value.text.empty()) value.text += ", ";
                value.text += item;
            }
            sd_bus_message_exit_container(message);
            value.isText = true;
        }
    } else if (signature == "x") {
        number(std::int64_t{});
    } else if (signature == "t") {
        number(std::uint64_t{});
    } else if (signature == "y") {
        number(std::uint8_t{});
    } else if (signature == "i" || signature == "b") {
        number(int{});
    } else if (signature == "u") {
        number(std::uint32_t{});
    } else if (signature == "d") {
        number(double{});
    } else {
        sd_bus_message_skip(message, signature.c_str());
    }
    sd_bus_message_exit_container(message);
    return value;
}

// Calls handle(key) for each entry of an a{sv}; it must consume the value.
template <typename Handler>
bool readDictionary(sd_bus_message* message, Handler handle) {
    if (sd_bus_message_enter_container(message, 'a', "{sv}") < 0) return false;
    while (sd_bus_message_enter_container(message, 'e', "sv") > 0) {
        const char* key = nullptr;
        if (sd_bus_message_read_basic(message, 's', &key) <= 0) return false;
        handle(std::string_view(key));
        if (sd_bus_message_exit_container(message) < 0) return false;
    }
    return sd_bus_message_exit_container(message) >= 0;
}

// The milliseconds a poll loop may sleep before the bus wants attention again
// (-1 = no limit).
inline int timeout(sd_bus* bus) {
    std::uint64_t until = UINT64_MAX;
    if (!bus || sd_bus_get_timeout(bus, &until) < 0 || until == UINT64_MAX) return -1;
    timespec now{};
    clock_gettime(CLOCK_MONOTONIC, &now);
    const std::uint64_t current =
        static_cast<std::uint64_t>(now.tv_sec) * 1'000'000 + now.tv_nsec / 1000;
    if (until <= current) return 0;
    return static_cast<int>(std::min<std::uint64_t>((until - current + 999) / 1000, INT_MAX));
}

}  // namespace dbus
