#pragma once

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include <xkbcommon/xkbcommon.h>

#include "keys.hpp"
#include "protocols.hpp"

class Host;
class PointerTarget;

// The seat's pointer: forwards events to the bar under it and sets the cursor.
class Input {
public:
    Input(Host& host, wl_seat* seat);
    ~Input();
    Input(const Input&) = delete;
    Input& operator=(const Input&) = delete;

    // Call when what lies under the pointer may have changed.
    void updateCursor();

    // Text from the clipboard, for Ctrl+V; empty if there is none.
    std::string clipboardText();
    // The data device manager, once the globals are known.
    void attachClipboard(wl_data_device_manager* manager);
    // The files on the clipboard (copied in a file manager), if any.
    std::vector<std::string> clipboardFiles();
    bool clipboardHasFiles() const;

    // Drags files away from a surface, from within its button press: to the shell's own desktop, or to any
    // other program. `icon` is the picture at the pointer. `done` is called when it is over.
    bool startDrag(wl_surface* origin, wl_surface* icon, std::vector<std::string> files, std::function<void()> done);
    // Ctrl or Shift is held, as far as the keyboard has told.
    bool ctrlHeld() const;
    bool shiftHeld() const;
    // Caps Lock is on.
    bool capsLock() const;
    wl_seat* seat() const { return seat_; }
    // Held keys repeat: when the next repeat is due (-1 if none), and doing it.
    int repeatTimeout() const;
    void repeatTick();

private:
    void releasePointer();
    void releaseKeyboard();
    PointerTarget* focusedTarget() const;

    static void onCapabilities(void* data, wl_seat* seat, std::uint32_t capabilities);
    static void onEnter(void* data, wl_pointer* pointer, std::uint32_t serial, wl_surface* surface,
                        wl_fixed_t x, wl_fixed_t y);
    static void onLeave(void* data, wl_pointer* pointer, std::uint32_t serial, wl_surface* surface);
    static void onMotion(void* data, wl_pointer* pointer, std::uint32_t time, wl_fixed_t x,
                         wl_fixed_t y);
    static void onButton(void* data, wl_pointer* pointer, std::uint32_t serial, std::uint32_t time,
                         std::uint32_t button, std::uint32_t state);
    static void onAxis(void* data, wl_pointer* pointer, std::uint32_t time, std::uint32_t axis,
                       wl_fixed_t value);
    static void onAxisSource(void* data, wl_pointer* pointer, std::uint32_t source);
    static void onAxisStop(void* data, wl_pointer* pointer, std::uint32_t time,
                           std::uint32_t axis);
    static void onAxisDiscrete(void* data, wl_pointer* pointer, std::uint32_t axis,
                               std::int32_t steps);
    static void onFrame(void* data, wl_pointer* pointer);
    void keyPressed(std::uint32_t key, bool pressed);
    void stopRepeat();
    std::optional<KeyPress> translate(std::uint32_t keycode) const;
    static void onKeymap(void* data, wl_keyboard* keyboard, std::uint32_t format, int fd,
                         std::uint32_t size);
    static void onModifiers(void* data, wl_keyboard* keyboard, std::uint32_t serial,
                            std::uint32_t depressed, std::uint32_t latched, std::uint32_t locked,
                            std::uint32_t group);
    static void onRepeatInfo(void* data, wl_keyboard* keyboard, std::int32_t rate,
                             std::int32_t delay);
    static void onKey(void* data, wl_keyboard* keyboard, std::uint32_t serial, std::uint32_t time,
                      std::uint32_t key, std::uint32_t state);
    // Turns the scrolling gathered so far into whole steps.
    void flushScroll();

    Host& host_;
    wl_seat* seat_;
    wl_pointer* pointer_ = nullptr;
    wl_keyboard* keyboard_ = nullptr;
    wp_cursor_shape_device_v1* cursor_ = nullptr;
    wl_surface* focus_ = nullptr;  // only compared, never dereferenced
    std::uint32_t enterSerial_ = 0;
    std::uint32_t shape_ = 0;  // the cursor shape last sent, 0 = none yet

    xkb_context* xkb_ = nullptr;
    xkb_keymap* keymap_ = nullptr;
    xkb_state* xkbState_ = nullptr;
    std::int32_t repeatRate_ = 25;    // per second; 0 = no repeat
    std::int32_t repeatDelay_ = 600;  // ms before the first repeat
    std::optional<std::uint32_t> repeating_;  // the key held
    std::chrono::steady_clock::time_point nextRepeat_{};

    struct Offer {
        bool utf8 = false;
        bool plain = false;
        bool files = false;          // text/uri-list
        std::uint32_t action = 0;    // what the compositor settled on, for a drag
    };
    std::string receive(wl_data_offer* offer, const char* type, std::size_t limit, int milliseconds);
    void dragMoved(float x, float y);
    void dragOver();  // the offer over us goes

    wl_data_device_manager* dataManager_ = nullptr;
    std::uint32_t pressSerial_ = 0;
    // What is dragged over one of our surfaces.
    wl_data_offer* dragOffer_ = nullptr;
    wl_surface* dragSurface_ = nullptr;  // only compared
    std::uint32_t dragSerial_ = 0;
    float dragX_ = 0, dragY_ = 0;
    std::optional<bool> dragTaken_;
    // What is dragged away from here.
    wl_data_source* dragSource_ = nullptr;
    std::vector<std::string> dragFiles_;
    std::function<void()> dragDone_;
    void endDrag();
    wl_data_device* dataDevice_ = nullptr;
    std::map<wl_data_offer*, Offer> offers_;
    wl_data_offer* selection_ = nullptr;
    static void onDataOffer(void* data, wl_data_device* device, wl_data_offer* offer);
    static void onSelection(void* data, wl_data_device* device, wl_data_offer* offer);

    // Vertical scrolling in the current pointer frame.
    float scrolled_ = 0;  // distance
    int notches_ = 0;     // wheel clicks
    bool wheel_ = false;  // the source is a wheel
    float travel_ = 0;    // smooth distance not yet worth a step
};
