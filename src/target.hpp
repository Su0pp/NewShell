#pragma once

#include <string>
#include <vector>

// A surface that takes pointer input: the bar, and the control centre panel.
// Positions are in the surface's logical pixels.
class PointerTarget {
public:
    virtual ~PointerTarget() = default;

    // True if the control under the pointer changed.
    virtual bool pointerMoved(float x, float y) = 0;
    virtual void pointerButton(bool pressed) = 0;  // the left button
    virtual void pointerSecondary() = 0;           // a right click
    virtual void pointerMiddle() = 0;              // a middle click
    virtual void pointerScrolled(int steps) = 0;   // wheel notches, positive downwards
    virtual void pointerLeft() = 0;
    virtual bool overClickable() const = 0;
    virtual bool hidesCursor() const { return false; }

    // Files dragged over it. `internal` says they come from the shell's own desktop. True where they may be dropped.
    virtual bool dragOver(float, float, bool /*internal*/) { return false; }
    virtual void dragLeft() {}
    // Dropped there: `move` when the files should leave where they were.
    virtual void dropped(float, float, const std::vector<std::string>&, bool /*internal*/, bool /*move*/) {}
};
