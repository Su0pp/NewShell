#pragma once

#include <glib.h>

#include <string>

// A path as a file:// address.
inline std::string fileUri(const std::string& path) {
    gchar* uri = g_filename_to_uri(path.c_str(), nullptr, nullptr);
    std::string out = uri ? uri : "";
    g_free(uri);
    return out;
}
