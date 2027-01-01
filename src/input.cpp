#include "input.hpp"

#include <cctype>

#include <fcntl.h>
#include <linux/input-event-codes.h>
#include <poll.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <cstring>

#include <xkbcommon/xkbcommon-keysyms.h>

#include <glib.h>

#include "host.hpp"
#include "target.hpp"
#include "uri.hpp"

namespace {

// How far fingers travel on a touchpad for one step.
constexpr float smoothStep = 40;

// The local files of a text/uri-list.
std::vector<std::string> filesIn(const std::string& list) {
    std::vector<std::string> files;
    for (std::size_t start = 0; start < list.size();) {
        std::size_t end = list.find('\n', start);
        if (end == std::string::npos) end = list.size();
        std::string line = list.substr(start, end - start);
        start = end + 1;
        while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
        if (line.empty() || line[0] == '#') continue;
        if (gchar* path = g_filename_from_uri(line.c_str(), nullptr, nullptr)) {
            files.emplace_back(path);
            g_free(path);
        }
    }
    return files;
}

}  // namespace

Input::Input(Host& host, wl_seat* seat) : host_(host), seat_(seat) {
    static const wl_seat_listener seatListener = {
        .capabilities = onCapabilities,
        .name = [](void*, wl_seat*, const char*) {},
    };
    wl_seat_add_listener(seat_, &seatListener, this);
}

Input::~Input() {
    releasePointer();
    releaseKeyboard();
    if (dragSource_) wl_data_source_destroy(dragSource_);
    for (auto& [offer, info] : offers_) wl_data_offer_destroy(offer);
    if (dataDevice_) wl_data_device_destroy(dataDevice_);
    if (xkbState_) xkb_state_unref(xkbState_);
    if (keymap_) xkb_keymap_unref(keymap_);
    if (xkb_) xkb_context_unref(xkb_);
    if (wl_seat_get_version(seat_) >= WL_SEAT_RELEASE_SINCE_VERSION) {
        wl_seat_release(seat_);
    } else {
        wl_seat_destroy(seat_);
    }
}

void Input::releasePointer() {
    if (PointerTarget* bar = focusedTarget()) bar->pointerLeft();
    focus_ = nullptr;
    if (cursor_) wp_cursor_shape_device_v1_destroy(cursor_);
    cursor_ = nullptr;
    if (!pointer_) return;
    if (wl_pointer_get_version(pointer_) >= WL_POINTER_RELEASE_SINCE_VERSION) {
        wl_pointer_release(pointer_);
    } else {
        wl_pointer_destroy(pointer_);
    }
    pointer_ = nullptr;
}

void Input::releaseKeyboard() {
    if (!keyboard_) return;
    if (wl_keyboard_get_version(keyboard_) >= WL_KEYBOARD_RELEASE_SINCE_VERSION) {
        wl_keyboard_release(keyboard_);
    } else {
        wl_keyboard_destroy(keyboard_);
    }
    keyboard_ = nullptr;
}

PointerTarget* Input::focusedTarget() const { return focus_ ? host_.targetFor(focus_) : nullptr; }

// A hand over things that can be clicked, the normal arrow elsewhere.
void Input::updateCursor() {
    const PointerTarget* bar = focusedTarget();
    if (!bar || !cursor_) return;
    if (bar->hidesCursor()) {
        constexpr std::uint32_t hidden = 0xffffffff;  // not one of the shapes
        if (shape_ != hidden) wl_pointer_set_cursor(pointer_, enterSerial_, nullptr, 0, 0);
        shape_ = hidden;
        return;
    }
    const std::uint32_t shape = bar->overClickable() ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER
                                                     : WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT;
    if (shape == shape_) return;
    shape_ = shape;
    wp_cursor_shape_device_v1_set_shape(cursor_, enterSerial_, shape);
}

void Input::onCapabilities(void* data, wl_seat*, std::uint32_t capabilities) {
    auto& input = *static_cast<Input*>(data);
    const bool hasPointer = capabilities & WL_SEAT_CAPABILITY_POINTER;
    if (hasPointer && !input.pointer_) {
        // The seat is bound at version 5 at most, so later events never arrive.
        static const wl_pointer_listener pointerListener = [] {
            wl_pointer_listener listener{};
            listener.enter = onEnter;
            listener.leave = onLeave;
            listener.motion = onMotion;
            listener.button = onButton;
            listener.axis = onAxis;
            listener.frame = onFrame;
            listener.axis_source = onAxisSource;
            listener.axis_stop = onAxisStop;
            listener.axis_discrete = onAxisDiscrete;
            return listener;
        }();
        input.pointer_ = wl_seat_get_pointer(input.seat_);
        wl_pointer_add_listener(input.pointer_, &pointerListener, &input);
    } else if (!hasPointer && input.pointer_) {
        input.releasePointer();
    }

    // The keyboard: Escape closes popups, and a text field in the control centre
    // is typed into. Keys go through the compositor's keymap, so every layout works.
    const bool hasKeyboard = capabilities & WL_SEAT_CAPABILITY_KEYBOARD;
    if (hasKeyboard && !input.keyboard_) {
        static const wl_keyboard_listener keyboardListener = {
            .keymap = onKeymap,
            .enter = [](void* data, wl_keyboard*, std::uint32_t, wl_surface* surface, wl_array*) {
                static_cast<Input*>(data)->host_.keyboardMoved(surface);
            },
            .leave = [](void* data, wl_keyboard*, std::uint32_t, wl_surface*) {
                static_cast<Input*>(data)->stopRepeat();
                static_cast<Input*>(data)->host_.keyboardMoved(nullptr);
            },
            .key = onKey,
            .modifiers = onModifiers,
            .repeat_info = onRepeatInfo,
        };
        input.keyboard_ = wl_seat_get_keyboard(input.seat_);
        wl_keyboard_add_listener(input.keyboard_, &keyboardListener, &input);
    } else if (!hasKeyboard && input.keyboard_) {
        input.releaseKeyboard();
    }
}

void Input::onKeymap(void* data, wl_keyboard*, std::uint32_t format, int fd, std::uint32_t size) {
    auto& input = *static_cast<Input*>(data);
    if (format != WL_KEYBOARD_KEYMAP_FORMAT_XKB_V1) {
        close(fd);
        return;
    }
    void* map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return;
    if (!input.xkb_) input.xkb_ = xkb_context_new(XKB_CONTEXT_NO_FLAGS);
    xkb_keymap* keymap = nullptr;
    if (input.xkb_) {
        keymap = xkb_keymap_new_from_string(input.xkb_, static_cast<const char*>(map),
                                            XKB_KEYMAP_FORMAT_TEXT_V1, XKB_KEYMAP_COMPILE_NO_FLAGS);
    }
    munmap(map, size);
    if (!keymap) return;
    xkb_state* state = xkb_state_new(keymap);
    if (input.xkbState_) xkb_state_unref(input.xkbState_);
    if (input.keymap_) xkb_keymap_unref(input.keymap_);
    input.keymap_ = keymap;
    input.xkbState_ = state;
}

void Input::onModifiers(void* data, wl_keyboard*, std::uint32_t, std::uint32_t depressed,
                        std::uint32_t latched, std::uint32_t locked, std::uint32_t group) {
    auto& input = *static_cast<Input*>(data);
    if (input.xkbState_)
        xkb_state_update_mask(input.xkbState_, depressed, latched, locked, 0, 0, group);
    input.host_.modifiersChanged();
}

bool Input::capsLock() const {
    return xkbState_ && xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CAPS, XKB_STATE_MODS_LOCKED) > 0;
}

void Input::onRepeatInfo(void* data, wl_keyboard*, std::int32_t rate, std::int32_t delay) {
    auto& input = *static_cast<Input*>(data);
    input.repeatRate_ = rate;
    input.repeatDelay_ = delay;
}

// What a key does to a text field; nothing for keys that are not for typing.
std::optional<KeyPress> Input::translate(std::uint32_t keycode) const {
    if (!xkbState_) return std::nullopt;
    KeyPress press;
    const auto active = [&](const char* name) {
        return xkb_state_mod_name_is_active(xkbState_, name, XKB_STATE_MODS_EFFECTIVE) > 0;
    };
    press.ctrl = active(XKB_MOD_NAME_CTRL);
    press.shift = active(XKB_MOD_NAME_SHIFT);
    const bool alt = active(XKB_MOD_NAME_ALT);
    const bool logo = active(XKB_MOD_NAME_LOGO);
    const xkb_keysym_t sym = xkb_state_key_get_one_sym(xkbState_, keycode);
    switch (sym) {
        case XKB_KEY_BackSpace: press.kind = KeyPress::Kind::Backspace; return press;
        case XKB_KEY_Delete: press.kind = KeyPress::Kind::Delete; return press;
        case XKB_KEY_Left: press.kind = KeyPress::Kind::Left; return press;
        case XKB_KEY_Right: press.kind = KeyPress::Kind::Right; return press;
        case XKB_KEY_Home: press.kind = KeyPress::Kind::Home; return press;
        case XKB_KEY_End: press.kind = KeyPress::Kind::End; return press;
        case XKB_KEY_Up: press.kind = KeyPress::Kind::Up; return press;
        case XKB_KEY_Down: press.kind = KeyPress::Kind::Down; return press;
        case XKB_KEY_Tab: press.kind = KeyPress::Kind::Tab; return press;
        case XKB_KEY_ISO_Left_Tab:
            press.kind = KeyPress::Kind::Tab;
            press.shift = true;
            return press;
        case XKB_KEY_Page_Up: press.kind = KeyPress::Kind::PageUp; return press;
        case XKB_KEY_Page_Down: press.kind = KeyPress::Kind::PageDown; return press;
        case XKB_KEY_F2: press.kind = KeyPress::Kind::Rename; return press;
        case XKB_KEY_Menu: press.kind = KeyPress::Kind::Menu; return press;
        case XKB_KEY_Return:
        case XKB_KEY_KP_Enter: press.kind = KeyPress::Kind::Enter; return press;
        case XKB_KEY_Insert:
            if (press.shift) {
                press.kind = KeyPress::Kind::Paste;
                return press;
            }
            return std::nullopt;
        default: break;
    }
    if (press.ctrl && (sym == XKB_KEY_v || sym == XKB_KEY_V)) {
        press.kind = KeyPress::Kind::Paste;
        return press;
    }
    if (press.ctrl && (sym == XKB_KEY_a || sym == XKB_KEY_A)) {
        press.kind = KeyPress::Kind::SelectAll;
        return press;
    }
    if (press.ctrl && (sym == XKB_KEY_c || sym == XKB_KEY_C)) {
        press.kind = KeyPress::Kind::Copy;
        return press;
    }
    if (press.ctrl && (sym == XKB_KEY_x || sym == XKB_KEY_X)) {
        press.kind = KeyPress::Kind::Cut;
        return press;
    }
    // Ctrl and a letter nothing above uses: for those who want shortcuts (the overview's Ctrl+W).
    if (press.ctrl && !alt && !logo && sym < 0x80 && std::isalpha(static_cast<int>(sym))) {
        press.kind = KeyPress::Kind::Shortcut;
        press.text.assign(1, static_cast<char>(std::tolower(static_cast<int>(sym))));
        return press;
    }
    if (press.ctrl || alt || logo) return std::nullopt;  // shortcuts are not text
    char buffer[16] = {};
    const int length = xkb_state_key_get_utf8(xkbState_, keycode, buffer, sizeof buffer);
    if (length <= 0) return std::nullopt;
    const unsigned char first = static_cast<unsigned char>(buffer[0]);
    if (first < 0x20 || first == 0x7f) return std::nullopt;  // control characters
    press.kind = KeyPress::Kind::Text;
    press.text.assign(buffer, static_cast<std::size_t>(length));
    return press;
}

void Input::stopRepeat() { repeating_.reset(); }

void Input::keyPressed(std::uint32_t key, bool pressed) {
    if (!pressed) {
        if (repeating_ && *repeating_ == key) stopRepeat();
        return;
    }
    // By the layout, which may have Escape somewhere else (on Caps Lock, say). Codes are 8 higher in xkb.
    const bool escape = xkbState_ ? xkb_state_key_get_one_sym(xkbState_, key + 8) == XKB_KEY_Escape : key == KEY_ESC;
    if (escape) {
        host_.dismissPopups();
        return;
    }
    const std::uint32_t keycode = key + 8;  // evdev to xkb
    const std::optional<KeyPress> press = translate(keycode);
    if (!press) return;
    host_.typed(*press);
    // Held keys repeat; Enter and paste do not.
    const bool repeats = press->kind != KeyPress::Kind::Enter &&
                         press->kind != KeyPress::Kind::Paste && press->kind != KeyPress::Kind::SelectAll &&
                         press->kind != KeyPress::Kind::Copy && press->kind != KeyPress::Kind::Cut && keymap_ &&
                         xkb_keymap_key_repeats(keymap_, keycode) && repeatRate_ > 0;
    if (repeats) {
        repeating_ = key;
        nextRepeat_ = std::chrono::steady_clock::now() + std::chrono::milliseconds(repeatDelay_);
    } else {
        stopRepeat();
    }
}

int Input::repeatTimeout() const {
    if (!repeating_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(
        nextRepeat_ - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

void Input::repeatTick() {
    if (!repeating_ || repeatRate_ <= 0) return;
    const auto now = std::chrono::steady_clock::now();
    const auto step = std::chrono::microseconds(1'000'000 / repeatRate_);
    // A late round makes up what it missed, but never more than a few at once.
    for (int fired = 0; fired < 5 && repeating_ && now >= nextRepeat_; ++fired) {
        if (const std::optional<KeyPress> press = translate(*repeating_ + 8)) host_.typed(*press);
        nextRepeat_ += step;
    }
    if (now >= nextRepeat_) nextRepeat_ = now + step;
}

// ---- The clipboard ----------------------------------------------------------

void Input::attachClipboard(wl_data_device_manager* manager) {
    if (!manager || dataDevice_) return;
    static const wl_data_device_listener listener = {
        .data_offer = onDataOffer,
        .enter =
            [](void* data, wl_data_device*, std::uint32_t serial, wl_surface* surface, wl_fixed_t x, wl_fixed_t y,
               wl_data_offer* offer) {
                auto& self = *static_cast<Input*>(data);
                self.dragOver();
                self.dragOffer_ = offer;
                self.dragSurface_ = surface;
                self.dragSerial_ = serial;
                self.dragMoved(static_cast<float>(wl_fixed_to_double(x)), static_cast<float>(wl_fixed_to_double(y)));
            },
        .leave = [](void* data, wl_data_device*) { static_cast<Input*>(data)->dragOver(); },
        .motion =
            [](void* data, wl_data_device*, std::uint32_t, wl_fixed_t x, wl_fixed_t y) {
                static_cast<Input*>(data)->dragMoved(static_cast<float>(wl_fixed_to_double(x)),
                                                     static_cast<float>(wl_fixed_to_double(y)));
            },
        .drop =
            [](void* data, wl_data_device*) {
                auto& self = *static_cast<Input*>(data);
                PointerTarget* target = self.dragSurface_ ? self.host_.targetFor(self.dragSurface_) : nullptr;
                const auto info = self.offers_.find(self.dragOffer_);
                if (!target || !self.dragTaken_.value_or(false) || info == self.offers_.end()) {
                    self.dragOver();
                    return;
                }
                // Its own files need no round trip (and could not make one: both ends are here).
                const bool internal = self.dragSource_ != nullptr;
                const std::vector<std::string> files =
                    internal ? self.dragFiles_ : filesIn(self.receive(self.dragOffer_, "text/uri-list", 1024 * 1024, 1000));
                const std::uint32_t action = info->second.action;
                if (action != 0) wl_data_offer_finish(self.dragOffer_);
                target->dragLeft();
                if (!files.empty())
                    target->dropped(self.dragX_, self.dragY_, files, internal,
                                    internal || action == WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
                self.dragSurface_ = nullptr;
                self.dragOver();
            },
        .selection = onSelection,
    };
    dataManager_ = manager;
    dataDevice_ = wl_data_device_manager_get_data_device(manager, seat_);
    wl_data_device_add_listener(dataDevice_, &listener, this);
}

void Input::onDataOffer(void* data, wl_data_device*, wl_data_offer* offer) {
    auto& input = *static_cast<Input*>(data);
    static const wl_data_offer_listener listener = {
        .offer =
            [](void* d, wl_data_offer* o, const char* mime) {
                auto& self = *static_cast<Input*>(d);
                const std::string_view type = mime;
                Offer& info = self.offers_[o];
                if (type == "text/plain;charset=utf-8") info.utf8 = true;
                if (type == "text/plain") info.plain = true;
                if (type == "text/uri-list") info.files = true;
            },
        .source_actions = [](void*, wl_data_offer*, std::uint32_t) {},
        .action = [](void* d, wl_data_offer* o, std::uint32_t action) { static_cast<Input*>(d)->offers_[o].action = action; },
    };
    input.offers_[offer];
    wl_data_offer_add_listener(offer, &listener, &input);
}

void Input::onSelection(void* data, wl_data_device*, wl_data_offer* offer) {
    auto& input = *static_cast<Input*>(data);
    // Offers that are not the selection are of no use.
    for (auto it = input.offers_.begin(); it != input.offers_.end();) {
        if (it->first != offer && it->first != input.dragOffer_) {
            wl_data_offer_destroy(it->first);
            it = input.offers_.erase(it);
        } else {
            ++it;
        }
    }
    input.selection_ = offer;
}

std::string Input::clipboardText() {
    const auto found = selection_ ? offers_.find(selection_) : offers_.end();
    if (found == offers_.end() || (!found->second.utf8 && !found->second.plain)) return {};
    // A password, not a document.
    return receive(selection_, found->second.utf8 ? "text/plain;charset=utf-8" : "text/plain", 1024, 500);
}

bool Input::clipboardHasFiles() const {
    const auto found = selection_ ? offers_.find(selection_) : offers_.end();
    return found != offers_.end() && found->second.files;
}

std::vector<std::string> Input::clipboardFiles() {
    if (!clipboardHasFiles()) return {};
    return filesIn(receive(selection_, "text/uri-list", 1024 * 1024, 1000));
}

std::string Input::receive(wl_data_offer* offer, const char* type, std::size_t limit, int milliseconds) {
    int fds[2];
    if (pipe2(fds, O_CLOEXEC) < 0) return {};
    wl_data_offer_receive(offer, type, fds[1]);
    close(fds[1]);
    wl_display_flush(host_.display());
    std::string text;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(milliseconds);
    for (;;) {
        const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now());
        if (left.count() <= 0) break;
        pollfd waiting{fds[0], POLLIN, 0};
        if (poll(&waiting, 1, static_cast<int>(left.count())) <= 0) break;
        char buffer[4096];
        const ssize_t got = read(fds[0], buffer, sizeof buffer);
        if (got <= 0) break;
        text.append(buffer, static_cast<std::size_t>(got));
        if (text.size() > limit) break;
    }
    close(fds[0]);
    text.resize(std::min(text.size(), limit));
    return text;
}

// ---- Files dragged ----------------------------------------------------------

bool Input::ctrlHeld() const {
    return xkbState_ && xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_CTRL, XKB_STATE_MODS_EFFECTIVE) > 0;
}

bool Input::shiftHeld() const {
    return xkbState_ && xkb_state_mod_name_is_active(xkbState_, XKB_MOD_NAME_SHIFT, XKB_STATE_MODS_EFFECTIVE) > 0;
}

void Input::dragMoved(float x, float y) {
    dragX_ = x;
    dragY_ = y;
    const auto info = offers_.find(dragOffer_);
    if (!dragOffer_ || info == offers_.end()) return;
    PointerTarget* target = dragSurface_ ? host_.targetFor(dragSurface_) : nullptr;
    const bool internal = dragSource_ != nullptr;
    const bool taken = target && info->second.files && target->dragOver(x, y, internal);
    if (dragTaken_ == taken) return;
    dragTaken_ = taken;
    wl_data_offer_accept(dragOffer_, dragSerial_, taken ? "text/uri-list" : nullptr);
    const std::uint32_t copy = WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY, move = WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE;
    // Files from elsewhere are copied unless the other side insists: nothing disappears by a slip of the hand.
    wl_data_offer_set_actions(dragOffer_, taken ? copy | move : 0, taken ? (internal ? move : copy) : 0);
}

void Input::dragOver() {
    if (dragSurface_)
        if (PointerTarget* target = host_.targetFor(dragSurface_)) target->dragLeft();
    dragSurface_ = nullptr;
    dragTaken_.reset();
    if (dragOffer_ && dragOffer_ != selection_) {
        offers_.erase(dragOffer_);
        wl_data_offer_destroy(dragOffer_);
    }
    dragOffer_ = nullptr;
}

void Input::endDrag() {
    if (dragSource_) wl_data_source_destroy(dragSource_);
    dragSource_ = nullptr;
    dragFiles_.clear();
    const auto done = std::move(dragDone_);
    dragDone_ = nullptr;
    if (done) done();
}

bool Input::startDrag(wl_surface* origin, wl_surface* icon, std::vector<std::string> files, std::function<void()> done) {
    if (!dataDevice_ || !dataManager_ || dragSource_ || files.empty() ||
        wl_data_device_manager_get_version(dataManager_) < WL_DATA_SOURCE_SET_ACTIONS_SINCE_VERSION)
        return false;
    static const wl_data_source_listener listener = {
        .target = [](void*, wl_data_source*, const char*) {},
        .send =
            [](void* data, wl_data_source*, const char* mime, std::int32_t fd) {
                const auto& self = *static_cast<Input*>(data);
                std::string text;
                const bool list = std::string_view(mime) == "text/uri-list";
                for (const std::string& file : self.dragFiles_)
                    text += list ? fileUri(file) + "\r\n" : (text.empty() ? "" : "\n") + file;
                std::size_t sent = 0;
                while (sent < text.size()) {
                    const ssize_t n = write(fd, text.data() + sent, text.size() - sent);
                    if (n < 0 && errno == EINTR) continue;
                    if (n <= 0) break;
                    sent += static_cast<std::size_t>(n);
                }
                close(fd);
            },
        .cancelled = [](void* data, wl_data_source*) { static_cast<Input*>(data)->endDrag(); },
        .dnd_drop_performed = [](void*, wl_data_source*) {},
        .dnd_finished = [](void* data, wl_data_source*) { static_cast<Input*>(data)->endDrag(); },
        .action = [](void*, wl_data_source*, std::uint32_t) {},
    };
    dragFiles_ = std::move(files);
    dragDone_ = std::move(done);
    dragSource_ = wl_data_device_manager_create_data_source(dataManager_);
    wl_data_source_add_listener(dragSource_, &listener, this);
    for (const char* type : {"text/uri-list", "text/plain;charset=utf-8", "text/plain"}) wl_data_source_offer(dragSource_, type);
    wl_data_source_set_actions(dragSource_, WL_DATA_DEVICE_MANAGER_DND_ACTION_COPY | WL_DATA_DEVICE_MANAGER_DND_ACTION_MOVE);
    wl_data_device_start_drag(dataDevice_, dragSource_, origin, icon, pressSerial_);
    return true;
}

void Input::onKey(void* data, wl_keyboard*, std::uint32_t, std::uint32_t, std::uint32_t key,
                  std::uint32_t state) {
    static_cast<Input*>(data)->keyPressed(key, state == WL_KEYBOARD_KEY_STATE_PRESSED);
}

void Input::onEnter(void* data, wl_pointer* pointer, std::uint32_t serial, wl_surface* surface,
                    wl_fixed_t x, wl_fixed_t y) {
    auto& input = *static_cast<Input*>(data);
    input.focus_ = surface;
    input.enterSerial_ = serial;
    input.shape_ = 0;  // the cursor must be set again after every enter
    input.travel_ = 0;
    if (!input.cursor_ && input.host_.cursorShapeManager()) {
        input.cursor_ =
            wp_cursor_shape_manager_v1_get_pointer(input.host_.cursorShapeManager(), pointer);
    }
    onMotion(data, pointer, 0, x, y);
}

void Input::onLeave(void* data, wl_pointer*, std::uint32_t, wl_surface*) {
    auto& input = *static_cast<Input*>(data);
    if (PointerTarget* bar = input.focusedTarget()) bar->pointerLeft();
    input.focus_ = nullptr;
}

void Input::onMotion(void* data, wl_pointer*, std::uint32_t, wl_fixed_t x, wl_fixed_t y) {
    auto& input = *static_cast<Input*>(data);
    if (PointerTarget* bar = input.focusedTarget()) {
        // Moving to something else ends a swipe: its leftover travel is dropped.
        if (bar->pointerMoved(static_cast<float>(wl_fixed_to_double(x)),
                              static_cast<float>(wl_fixed_to_double(y))))
            input.travel_ = 0;
        input.updateCursor();
    }
}

void Input::onButton(void* data, wl_pointer*, std::uint32_t serial, std::uint32_t, std::uint32_t button,
                     std::uint32_t state) {
    auto& input = *static_cast<Input*>(data);
    PointerTarget* bar = input.focusedTarget();
    if (!bar) return;
    const bool pressed = state == WL_POINTER_BUTTON_STATE_PRESSED;
    if (pressed) input.pressSerial_ = serial;
    if (button == BTN_LEFT) bar->pointerButton(pressed);
    if (button == BTN_RIGHT && pressed) bar->pointerSecondary();
    if (button == BTN_MIDDLE && pressed) bar->pointerMiddle();
}

void Input::onAxis(void* data, wl_pointer* pointer, std::uint32_t, std::uint32_t axis,
                   wl_fixed_t value) {
    auto& input = *static_cast<Input*>(data);
    if (axis != WL_POINTER_AXIS_VERTICAL_SCROLL) return;
    input.scrolled_ += static_cast<float>(wl_fixed_to_double(value));
    // Very old seats send no frame events to end a group.
    if (wl_pointer_get_version(pointer) < WL_POINTER_FRAME_SINCE_VERSION) input.flushScroll();
}

void Input::onAxisSource(void* data, wl_pointer*, std::uint32_t source) {
    static_cast<Input*>(data)->wheel_ = source == WL_POINTER_AXIS_SOURCE_WHEEL;
}

// Fingers lifted: leftover travel does not carry into the next swipe.
void Input::onAxisStop(void* data, wl_pointer*, std::uint32_t, std::uint32_t axis) {
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) static_cast<Input*>(data)->travel_ = 0;
}

void Input::onAxisDiscrete(void* data, wl_pointer*, std::uint32_t axis, std::int32_t steps) {
    if (axis == WL_POINTER_AXIS_VERTICAL_SCROLL) static_cast<Input*>(data)->notches_ += steps;
}

void Input::onFrame(void* data, wl_pointer*) { static_cast<Input*>(data)->flushScroll(); }

void Input::flushScroll() {
    // A wheel counts its clicks (a fine-grained one reports distance in between,
    // which is ignored). Everything else is measured by distance.
    int steps = notches_;
    if (notches_ == 0 && !wheel_) {
        travel_ += scrolled_;
        steps = static_cast<int>(travel_ / smoothStep);
        travel_ -= static_cast<float>(steps) * smoothStep;
    }
    scrolled_ = 0;
    notches_ = 0;
    wheel_ = false;
    if (steps == 0) return;
    if (PointerTarget* bar = focusedTarget()) {
        bar->pointerScrolled(steps);
        updateCursor();
    }
}
