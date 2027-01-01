#pragma once

#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace greeter {

inline std::string env(const char* name) {
    const char* value = std::getenv(name);
    return value ? value : "";
}

// A file's text; nothing when it is not a plain file or larger than it has any reason to be.
inline std::string readAll(const std::string& path, std::size_t most = 1 << 20) {
    std::error_code error;
    if (!std::filesystem::is_regular_file(path, error) || std::filesystem::file_size(path, error) > most) return {};
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

}  // namespace greeter
