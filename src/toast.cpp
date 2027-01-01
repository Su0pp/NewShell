#include "toast.hpp"

#include <algorithm>
#include <cmath>

#include "app.hpp"
#include "input.hpp"

namespace {

// Toasts start below the bar and its margin, like the panel.
constexpr int edgeOffset = theme::barHeight + 2 * theme::barMargin - 4;

}  // namespace

Toasts::Toasts(App& app, wl_output* output, std::string outputName)
    : ShellWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-toast"), outputName_(std::move(outputName)) {
    width_ = static_cast<int>(hubSurfaceWidth);
    height_ = 600;
    const bool bottom = app_.atBottom();
    place(edgeTop | edgeBottom | edgeRight, hubSurfaceWidth);
    zwlr_layer_surface_v1_set_margin(layer_, bottom ? 0 : edgeOffset, 0, bottom ? edgeOffset : 0, 0);
    map();
}

Toasts::~Toasts() {
    if (Notifications* notifications = app_.notifications()) notifications->holdToasts(false);
}

void Toasts::hideAll() {
    hidden_ = true;
    if (Notifications* notifications = app_.notifications()) notifications->holdToasts(false);
    requestRedraw();
}

bool Toasts::finished() const { return gone_ || (drawn_ && cards_.empty()); }

// Brings the cards in line with the notification service: new toasts come in,
// the ones it no longer shows start leaving, and the ones that changed (an app
// replaced its text) are redrawn.
void Toasts::sync() {
    Notifications* notifications = app_.notifications();
    // Toasts of one app fold into its newest (a critical one always has a card of its own): the
    // newest says how many others there are.
    std::vector<std::uint32_t> ids;
    std::map<std::uint32_t, int> more;
    if (notifications && !hidden_) {
        std::map<std::string, std::uint32_t> newest;
        for (const std::uint32_t id : notifications->toasts()) {
            const Notification* note = notifications->find(id);
            if (!note) continue;
            if (note->urgency < 2) {
                if (const auto seen = newest.find(note->app); seen != newest.end()) {
                    ++more[seen->second];
                    continue;
                }
                newest[note->app] = id;
            }
            ids.push_back(id);
        }
    }
    const bool changed = notifications && notifications->revision() != revision_;
    if (notifications) revision_ = notifications->revision();

    for (Card& card : cards_) {
        const bool wanted = std::ranges::find(ids, card.note.id) != ids.end();
        if (!wanted && !card.leaving) {
            card.leaving = true;
            card.present.setTarget(0.0f);
        }
        if (wanted && card.leaving) {  // it came back, as a replaced notification does
            card.leaving = false;
            card.present.setTarget(1.0f);
        }
    }
    // Newest first, so that is the order the stack has.
    std::vector<Card> next;
    for (const std::uint32_t id : ids) {
        const Notification* note = notifications->find(id);
        if (!note) continue;
        auto existing = std::ranges::find_if(cards_, [&](const Card& c) { return c.note.id == id; });
        if (existing == cards_.end()) {
            Card card;
            card.note = viewOf(*note, app_.renderer());
            card.present.jump(0.0f);
            card.present.setTarget(1.0f);
            next.push_back(std::move(card));
        } else {
            if (changed) existing->note = viewOf(*note, app_.renderer());
            next.push_back(std::move(*existing));
            cards_.erase(existing);
        }
    }
    for (Card& card : next) {
        const auto count = more.find(card.note.id);
        card.note.more = count == more.end() ? 0 : count->second;
    }
    // What is left was not in the list: those cards shrink away, below the rest.
    for (Card& card : cards_) next.push_back(std::move(card));
    cards_ = std::move(next);
}

void Toasts::advance(float seconds) {
    for (Card& card : cards_) card.present.step(seconds);
}

Scene Toasts::layout(Renderer&) {
    sync();
    // Cards that have shrunk away are forgotten.
    std::erase_if(cards_, [](const Card& card) {
        return card.leaving && card.present.value() <= 0.01f && card.present.resting();
    });

    ToastState state;
    state.scale = scale();
    state.atBottom = app_.atBottom();
    for (const Card& card : cards_) state.cards.push_back({card.note, card.present.value()});
    return layoutToasts(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
}

void Toasts::laidOut() {
    setInput(scene_.pills);  // everything beside the cards lets clicks through
    // Cards come and go under a pointer that stays where it is, and it decides whether toasts are held.
    const std::optional<Control> beneath = under();
    if (Notifications* notifications = app_.notifications(); notifications && beneath)
        notifications->holdToasts(beneath->kind != ControlKind::None);
}

bool Toasts::moving() const {
    return std::ranges::any_of(cards_, [](const Card& card) { return !card.present.resting(); });
}

bool Toasts::pointerMoved(float x, float y) {
    // While the pointer is on a toast none of them goes.
    if (Notifications* notifications = app_.notifications())
        notifications->holdToasts(scene_.controlAt(x, y).kind != ControlKind::None);
    return LayerWindow::pointerMoved(x, y);
}

void Toasts::pointerButton(bool pressed) {
    if (pressed) {
        ui_.press();
    } else {
        const Control clicked = ui_.release();
        activate(clicked);
    }
    requestRedraw();
}

void Toasts::pointerSecondary() {
    const Control& over = ui_.hovered();
    if (over.kind == ControlKind::NotificationCard || over.kind == ControlKind::NotificationAction ||
        over.kind == ControlKind::NotificationDismiss || over.kind == ControlKind::NotificationMute) {
        if (over.kind == ControlKind::NotificationMute) return;
        activate({ControlKind::NotificationDismiss, over.id.substr(0, over.id.find(':'))});
    }
}

void Toasts::pointerLeft() {
    if (Notifications* notifications = app_.notifications()) notifications->holdToasts(false);
    LayerWindow::pointerLeft();
}

void Toasts::activate(const Control& clicked) {
    Notifications* notifications = app_.notifications();
    if (!notifications) return;
    if (clicked.kind == ControlKind::NotificationMute) {
        // Silences the app and takes its toasts away.
        notifications->setMuted(clicked.id, true);
        for (const std::uint32_t shown : notifications->toasts()) {
            const Notification* note = notifications->find(shown);
            if (note && note->app == clicked.id) notifications->hideToast(shown);
        }
        app_.notificationsChanged();
        return;
    }
    const std::string number = clicked.id.substr(0, clicked.id.find(':'));
    std::uint32_t id = 0;
    try {
        id = static_cast<std::uint32_t>(std::stoul(number));
    } catch (...) {
        return;
    }
    switch (clicked.kind) {
        case ControlKind::NotificationCard: {
            const Notification* note = notifications->find(id);
            // A click goes to the app if it asked for that, else just clears the toast.
            if (note && note->hasDefault()) {
                notifications->invoke(id, "default");
            } else {
                notifications->hideToast(id);
            }
            break;
        }
        case ControlKind::NotificationDismiss: notifications->dismiss(id); break;
        case ControlKind::NotificationAction: {
            const std::size_t colon = clicked.id.find(':');
            if (colon != std::string::npos) notifications->invoke(id, clicked.id.substr(colon + 1));
            break;
        }
        default: return;
    }
    app_.notificationsChanged();
}

