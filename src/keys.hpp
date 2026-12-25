#pragma once

#include <cstdint>
#include <string>

// A key press as a text field wants it: what it types and which key it is.
struct KeyPress {
    enum class Kind { Text, Backspace, Delete, Left, Right, Home, End, Enter, Paste, SelectAll, Copy, Cut, Up, Down, Tab, PageUp, PageDown, Menu, Rename, Shortcut, Other };
    Kind kind = Kind::Other;
    std::string text;  // for Text: the UTF-8 it types; for Shortcut: the letter held with Ctrl, lowercase
    bool ctrl = false;
    bool shift = false;
};
