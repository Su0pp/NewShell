#include "shell_window.hpp"

#include "app.hpp"

ShellWindow::ShellWindow(App& app, wl_output* output, zwlr_layer_shell_v1_layer layer, const char* name)
    : LayerWindow(app, output, layer, name), app_(app) {}
