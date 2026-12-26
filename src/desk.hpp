#pragma once

#include <chrono>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "deskfiles.hpp"
#include "keys.hpp"
#include "layer.hpp"

// What is chosen on the desktop and the name being typed: one for all monitors.
struct DeskState {
    std::set<std::string> chosen;
    std::string last;  // the one the arrow keys go on from
    // Renaming.
    std::string renaming;  // the file; "" when nothing is renamed
    std::string typed;
    std::size_t caret = 0;
    bool all = false;  // the name without its ending is marked: typing replaces it
    std::set<std::string> dragged;
    std::string renameSoon;  // a new folder: as soon as it is there
};

// Holds the keyboard while a name is typed: compositors do not all give it to a surface below the windows. It
// cannot be seen; a click anywhere is the end of the typing.
class KeyHold : public LayerWindow {
public:
    KeyHold(App& app, wl_output* output, std::string outputName);
    const std::string& outputName() const { return outputName_; }
    void pointerButton(bool pressed) override;
    void pointerSecondary() override { pointerButton(true); }

private:
    bool advance(float) override { return false; }
    Scene layout(Renderer&) override { return {}; }
    bool blank() const override { return true; }
    std::string outputName_;
};

// The icons on one monitor's desktop, above the wallpaper and below every window.
class Desk : public LayerWindow {
public:
    Desk(App& app, wl_output* output, std::string outputName);
    ~Desk() override;

    const std::string& outputName() const { return outputName_; }
    // The cells it has room for; none before the compositor has said how big it is.
    std::optional<DeskFolder::Grid> grid() const;
    void setInset(float top, float bottom);  // kept free for a dock that comes and goes

    void keyboard(bool here);
    void typed(const KeyPress& press);
    void escape();
    void startRename(const std::string& name);
    void endRename(bool keep);

    void pointerButton(bool pressed) override;
    void pointerSecondary() override;
    bool pointerMoved(float x, float y) override;
    void pointerLeft() override;
    bool overClickable() const override { return false; }
    bool dragOver(float x, float y, bool internal) override;
    void dragLeft() override;
    void dropped(float x, float y, const std::vector<std::string>& paths, bool internal, bool move) override;

private:
    using Clock = std::chrono::steady_clock;
    bool advance(float) override { return false; }
    Scene layout(Renderer& renderer) override;
    bool blank() const override;

    Rect cellAt(int column, int row) const;
    std::pair<int, int> cellOf(float x, float y) const;
    void choose(const std::string& name, bool more);
    void open(const std::string& name);
    void openChosen();
    void trashChosen();
    void copyChosen(bool asText);
    void sendChosen(const std::string& device);
    void wantKeyboard();
    void menuFor(const std::string& name, float x, float y);
    void menuForGround(float x, float y);
    void beginDrag();
    void problem(const std::string& text);

    std::string outputName_;
    std::optional<DeskFolder::Grid> laidOut_;
    float insetTop_ = 0, insetBottom_ = 0;
    int keyboardWanted_ = -1;  // the interactivity last asked for

    std::string pressed_;  // the file under a press that may become a drag
    float pressX_ = 0, pressY_ = 0;
    bool narrow_ = false;  // letting go leaves only the pressed one chosen
    std::optional<std::pair<float, float>> band_;  // where a rubber band started
    std::set<std::string> bandKept_;               // chosen before it
    std::string clicked_;
    Clock::time_point clickedAt_{};
    std::string dropInto_;  // the folder something is held over
    bool dropHere_ = false;

    struct DragPicture;
    std::unique_ptr<DragPicture> dragPicture_;
};
