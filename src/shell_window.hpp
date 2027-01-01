#pragma once

#include "layer.hpp"

class App;

// A layer window of the shell: one that knows the whole of it, not only what every program with windows has.
class ShellWindow : public LayerWindow {
protected:
    ShellWindow(App& app, wl_output* output, zwlr_layer_shell_v1_layer layer, const char* name);

    App& app_;
};
