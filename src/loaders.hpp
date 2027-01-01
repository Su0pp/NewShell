#pragma once

// Where pictures are read by loaders that gdk-pixbuf does not know of by itself, as with Nix: the build names their
// folders. Not with GDK_PIXBUF_MODULE_FILE, which every program started from here would inherit.
void addPictureLoaders();
