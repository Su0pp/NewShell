// Notifications: the cards, the control centre's list of them, and the toasts.
#include "hub.hpp"

using namespace drawing;

namespace {

constexpr const char* glyphClose = "\U000F0156";
constexpr const char* glyphChevronDown = "\U000F0140";
constexpr const char* glyphChevronRight = "\U000F0142";

// A notification card.
constexpr float notePad = 12;
constexpr float noteIcon = 40;
constexpr float noteIconGap = 10;
constexpr float noteLine = 16;
constexpr float noteActions = 30;
constexpr float noteGroup = 30;  // an app's heading
constexpr float noteBodySize = theme::textSm;

int bodyLinesShown(const NotificationView& note, bool toast) {
    return std::min(note.bodyLines, toast ? 3 : 2);
}

}  // namespace

NotificationView viewOf(const Notification& note, const Renderer& renderer) {
    NotificationView view;
    view.id = note.id;
    view.app = note.app;
    view.summary = note.summary;
    view.body = note.body;
    view.icon = note.icon;
    view.urgency = note.urgency;
    TextStyle body = text(theme::weightText, theme::onSurfaceVariant, noteBodySize);
    view.bodyLines = renderer.textLines(note.body, body, hubInner - 2 * notePad - noteIcon - noteIconGap);
    view.clickable = note.hasDefault();
    for (const auto& action : note.actions) {
        if (action.first != "default") view.actions.push_back(action);
    }
    const std::time_t when = std::chrono::system_clock::to_time_t(note.time);
    std::tm local{};
    localtime_r(&when, &local);
    view.time = std::format("{:02}:{:02}", local.tm_hour, local.tm_min);
    return view;
}

namespace drawing {

// One notification: its picture, who sent it and when, the title, the text
// that fits and the app's buttons.
Box HubBuilder::noteCard(const NotificationView& note, bool toast, bool interactive, bool muted) {
    const std::string id = std::to_string(note.id);
    const bool critical = note.urgency == 2;
    const theme::Color base = critical ? theme::mix(theme::surfaceContainerHigh, theme::errorContainer, 0.35f) : theme::surfaceContainerHigh;

    // The picture, or the app's first letter when it sent none.
    Box icon = note.icon ? picture(note.icon, 10)
                         : filled(stack(words(initial(note.app), text(theme::weightBold, theme::onSecondaryContainer, theme::textLg), 1, false)), 12, theme::secondaryContainer);

    const auto small = [&](ControlKind kind, const std::string& what, const char* glyph) {
        return roundButton({kind, what}, 22, glyph, 14, base, theme::onSurfaceVariant, true, {}, theme::shapeXs);
    };
    Box sender = row(words(note.app + "  \u00b7  " + note.time + (note.more > 0 ? std::format("  \u00b7  +{} more", note.more) : ""),
                           text(theme::weightText, muted ? theme::outline : theme::onSurfaceVariant, theme::textSm)).grow(),
                     // Silences the app: its toasts stop (it stays in the list, and the list's bell undoes it).
                     when(interactive && toast, [&] { return small(ControlKind::NotificationMute, note.app, glyphBellOff); }),
                     when(interactive, [&] { return small(ControlKind::NotificationDismiss, id, glyphClose); }))
                     .spaced(4).tall(16);

    const int lines = bodyLinesShown(note, toast);
    TextStyle body = text(theme::weightText, theme::onSurfaceVariant, noteBodySize);
    body.maxLines = lines;

    // Up to three buttons side by side, as wide as their labels need.
    std::vector<Box> actions;
    for (const auto& [key, caption] : note.actions | std::views::take(interactive ? 3 : 0))
        actions.push_back(chip({ControlKind::NotificationAction, id + ":" + key}, caption, std::clamp(static_cast<float>(caption.size()) * 7.0f + 24, 56.0f, 110.0f),
                               noteActions, theme::secondaryContainer, theme::onSecondaryContainer, theme::weightBold));

    Box content = column(std::move(sender), Box().tall(6), words(note.summary, text(theme::weightBold, theme::onSurface)).tall(20),
                         when(lines > 0, [&] { return column(words(note.body, body).tall(static_cast<float>(lines) * noteLine)).padded(2, 0, 0, 0); }),
                         when(!actions.empty(), [&] { return row(std::move(actions)).spaced(6).clipped().padded(10, 0, -2, 0); }))
                      .grow();
    Box card = row(column(std::move(icon).tall(noteIcon)).padded(2, 0, 0, 0).wide(noteIcon), std::move(content)).spaced(noteIconGap).padded(notePad - 2, notePad, notePad, notePad);
    if (critical) {
        Box strip([this](const Rect& r) { shape({r.x + 1, r.y + 16, 3, r.height - 32}, 1.5f, faded(theme::error, alpha)); });
        card = stack(std::move(strip), std::move(card));
    }
    return pressed(std::move(card), {ControlKind::NotificationCard, id}, cardRadius, base, theme::onSurface, interactive && (toast || note.clickable), theme::shapeMd);
}

// An app's heading in the list: the whole of it folds the group up or opens it.
Box HubBuilder::noteHeading(const std::string& app, std::size_t count) {
    const NotesView& notes = hub.notes;
    const bool muted = notes.muted.contains(app);
    const bool foldable = count > 1;
    Box name = row(when(foldable, [&] { return glyph(notes.folded.contains(app) ? glyphChevronRight : glyphChevronDown, 16, theme::onSurfaceVariant).wide(20); }),
                   words(app + (foldable ? std::format("  ({})", count) : ""), text(theme::weightBold, muted ? theme::outline : theme::onSurfaceVariant, theme::textSm)).grow())
                   .padded(0, 0, 0, 6);
    if (foldable) name.drawn([this, app](const Rect& r) { b.scene.hits.push_back({r, {ControlKind::NotificationGroup, app}}); });
    const auto small = [&](ControlKind kind, const char* icon, theme::Color color, theme::Color ink) {
        return roundButton({kind, app}, 26, icon, 15, color, ink, true, {}, theme::shapeXs);
    };
    Box heading = row(std::move(name).grow(),
               when(!notes.history, [&] {
                   return row(small(ControlKind::NotificationMute, muted ? glyphBellOff : glyphBell, muted ? theme::tertiaryContainer : theme::surfaceContainer,
                                    muted ? theme::onTertiaryContainer : theme::onSurfaceVariant),
                              small(ControlKind::NotificationGroupClear, glyphClose, theme::surfaceContainer, theme::onSurfaceVariant))
                       .spaced(4);
               }))
        .spaced(8).padded(0, 4, 0, 0).tall(noteGroup);
    // A little nearer to its cards than they are to each other.
    return column(std::move(heading)).padded(0, 0, -2, 0).leads();
}

// An app whose toasts stay away, with a way to undo that.
Box HubBuilder::silencedRow(const std::string& app) {
    return filled(row(glyph(glyphBellOff, 16, theme::onSurfaceVariant).wide(24), words(app, text(theme::weightBold, theme::onSurface, theme::textSm)).grow(),
                      Box().wide(2), chip({ControlKind::NotificationMute, app}, "Unmute", 82, 28, theme::primaryContainer, theme::onPrimaryContainer, theme::weightText))
                      .spaced(6).padded(0, 10, 0, 12).tall(38),
                  14, theme::surfaceContainerHigh);
}

// The notifications, grouped by app: a heading with a mute and a clear button,
// then that app's cards. Scrolls by whole rows.
Box HubBuilder::notifications() {
    const NotesView& notes = hub.notes;
    const auto act = [&](ControlKind kind, const char* caption, float width) {
        return pressed(stack(words(caption, text(theme::weightText, theme::onSurfaceVariant), 1, false)), {kind}, 16, theme::surfaceContainerHigh, theme::onSurface).wide(width);
    };
    const bool elsewhere = notes.history || notes.silenced;
    const bool anything = notes.silenced ? false : notes.history ? notes.kept > 0 : notes.listed > 0;
    const theme::Color ink = theme::onTertiaryContainer;
    Box head = row(words(notes.silenced ? "Silenced" : notes.history ? "History" : "Notifications", text(theme::weightBold, theme::onSurface, theme::textLg)).grow(),
                   // The muted apps, as a chip that counts them; only while there are any.
                   when(!notes.silencedApps.empty() && !elsewhere, [&] {
                       return pressed(row(glyph(glyphBellOff, 15, ink).wide(22), words(std::to_string(notes.silencedApps.size()), text(theme::weightBold, ink), 1, false).wide(22))
                                          .spaced(-2).padded(0, 4, 0, 6),
                                      {ControlKind::NotificationsSilenced}, 16, theme::tertiaryContainer, ink)
                           .wide(52);
                   }),
                   when(anything, [&] { return act(ControlKind::NotificationsClear, notes.history ? "Clear" : "Clear all", notes.history ? 64 : 82); }),
                   act(ControlKind::NotificationsHistory, elsewhere ? "Back" : "History", elsewhere ? 64 : 88))
                   .spaced(8).padded(0, 0, 0, 6).tall(32);

    Box list = notes.silenced || !notes.items.empty() ? Box() : nothing(hub.dnd ? glyphBellOff : glyphBell, notes.history ? "Nothing dismissed" : "No notifications");
    list.grow().drawn([this, &notes](const Rect& r) {
        b.scene.hits.push_back({r, {ControlKind::NotificationList}});
        std::vector<Box> rows;
        if (notes.silenced) {
            for (const std::string& app : notes.silencedApps) rows.push_back(silencedRow(app));
            b.scene.hiddenNotes = placeList(std::move(rows), r, hubGap, notes.scroll, 0);
            return;
        }
        std::vector<std::string> apps;
        for (const NotificationView& note : notes.items)
            if (std::ranges::find(apps, note.app) == apps.end()) apps.push_back(note.app);
        for (const std::string& app : apps) {
            const auto count = static_cast<std::size_t>(std::ranges::count(notes.items, app, &NotificationView::app));
            rows.push_back(noteHeading(app, count));
            const bool folded = count > 1 && notes.folded.contains(app);
            for (const NotificationView& note : notes.items) {
                if (note.app != app) continue;
                rows.push_back(noteCard(note, false, !notes.history, notes.muted.contains(app)));
                if (folded) break;  // only the newest of a folded group
            }
        }
        b.scene.hiddenNotes = placeList(std::move(rows), r, hubGap, notes.scroll, 0);
    });
    return column(std::move(head), std::move(list)).spaced(8).padded(6, 0, 0, 0);
}

void HubBuilder::toastStack(const ToastState& toasts) {
    layerTo(nullptr);
    // Each card is laid out top down, as a card always reads; for a bottom bar
    // the stack as a whole sits at the bottom, newest nearest the bar.
    std::vector<std::pair<Box, float>> cards;  // and how much of each is there
    float total = 0;
    for (const ToastCard& toast : toasts.cards) {
        Box& card = cards.emplace_back(noteCard(toast.note, true, true, false), clamp01(toast.present)).first;
        card.fit(height);
        total += (card.height() + hubGap) * cards.back().second;
    }
    if (toasts.atBottom) std::ranges::reverse(cards);
    // The stack starts at the surface's top edge, or ends at its bottom edge.
    float y = toasts.atBottom ? std::max(0.0f, height - total + hubGap) : 0;
    for (const auto& [card, present] : cards) {
        // The area a click may land on, for the surface's input region.
        b.scene.pills.push_back({originX + hubMargin, originY + y, hubInner, card.height() * present});
        // A toast slides in from the edge and fades.
        alpha = present;
        card.place(at(hubMargin, b.whole(y), hubInner, card.height(), b.whole((1 - present) * 48)));
        y += (card.height() + hubGap) * present;
    }
}

}  // namespace drawing

Scene layoutToasts(float width, float height, const ToastState& toasts, const Interaction& ui) {
    (void)width;
    HubState shell;
    shell.scale = toasts.scale;
    shell.slide = 1;  // the card column sits where the panel's would
    HubBuilder builder{shell, ui, height};
    builder.toastStack(toasts);
    return std::move(builder.b.scene);
}
