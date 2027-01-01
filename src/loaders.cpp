#include "loaders.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>

#include <algorithm>
#include <cstdio>
#include <string>

#ifdef NEWSHELL_PIXBUF_LOADERS
// Kept in one piece: a compiler may build a string out of parts of it, and Nix knows what a package needs by the whole
// paths it finds in the program.
[[gnu::used]] extern const char pictureLoaderFolders[];
const char pictureLoaderFolders[] = NEWSHELL_PIXBUF_LOADERS;
#endif

void addPictureLoaders() {
#ifdef NEWSHELL_PIXBUF_LOADERS
    const std::string folders = pictureLoaderFolders;
    for (std::size_t at = 0; at < folders.size();) {
        const std::size_t end = std::min(folders.find(':', at), folders.size());
        const std::string folder = folders.substr(at, end - at);
        GError* error = nullptr;
        if (!folder.empty() && !gdk_pixbuf_init_modules(folder.c_str(), &error))
            std::fprintf(stderr, "pictures: no loaders from %s: %s\n", folder.c_str(), error ? error->message : "unknown");
        g_clear_error(&error);
        at = end + 1;
    }
#endif
}
