#include "loaders.hpp"

#include <gdk-pixbuf/gdk-pixbuf.h>

#include <algorithm>
#include <cstdio>
#include <string>

void addPictureLoaders() {
#ifdef NEWSHELL_PIXBUF_LOADERS
    const std::string folders = NEWSHELL_PIXBUF_LOADERS;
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
