#pragma once

#include <string>
#include <string_view>

// NixOS starts many programs through a small script that sets their environment, and the program itself is then called
// ".name-wrapped". This gives the name back. /proc/<pid>/comm cuts names to 15 characters, so the ending may be a part
// of itself, or missing altogether.
inline std::string programName(std::string_view name) {
    constexpr std::string_view ending = "-wrapped";
    if (name.size() < 2 || name.front() != '.') return std::string(name);
    for (std::size_t length = ending.size(); length > 0; --length) {
        // Only a name that was cut can end in the middle of it.
        if (length < ending.size() && name.size() != 15) break;
        if (name.size() > length + 1 && name.ends_with(ending.substr(0, length))) return std::string(name.substr(1, name.size() - 1 - length));
    }
    return std::string(name.size() == 15 ? name.substr(1) : name);
}

// Whether a name from /proc/<pid>/comm is this program's.
inline bool isProgram(std::string_view comm, std::string_view program) {
    if (comm == program.substr(0, 15)) return true;
    if (!comm.starts_with('.')) return false;
    const std::string name = programName(comm);
    return name == program || (comm.size() == 15 && name.size() == 14 && program.starts_with(name));
}
