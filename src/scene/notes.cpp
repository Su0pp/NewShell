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
constexpr float noteTextX = notePad + noteIcon + 10;
constexpr float noteLine = 16;
constexpr float noteGap = 8;
constexpr float noteActions = 30;
constexpr float noteGroup = 30;
constexpr int noteTitleSize = theme::textMd;
constexpr float noteBodySize = theme::textSm;

int bodyLinesShown(const NotificationView& note, bool toast) {
    return std::min(note.bodyLines, toast ? 3 : 2);
}

float noteHeight(const NotificationView& note, bool toast, bool interactive) {
    const int lines = bodyLinesShown(note, toast);
    const bool buttons = interactive && !note.actions.empty();
    return std::max(notePad * 2 + noteIcon,
                    notePad + 40 + (lines ? 2 + lines * noteLine : 0) +
                        (buttons ? 8 + noteActions : 0) + notePad);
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
    view.bodyLines = renderer.textLines(note.body, body, hubInner - noteTextX - notePad);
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
// that fits and the app's buttons. Returns its height.
float HubBuilder::noteCard(float y, const NotificationView& note, bool toast, bool interactive,
                           bool muted, float alpha, float dx) {
    const float height = noteHeight(note, toast, interactive);
    const Rect card = at(hubMargin, y, hubInner, height, dx);
    const Control control{ControlKind::NotificationCard, std::to_string(note.id)};
    const bool critical = note.urgency == 2;
    const theme::Color base =
        critical ? theme::mix(theme::surfaceContainerHigh, theme::errorContainer, 0.35f)
                 : theme::surfaceContainerHigh;
    const bool clickable = interactive && (toast || note.clickable);
    const float radius = clickable ? b.pressedRadius(control, theme::shapeLg, theme::shapeMd)
                                   : theme::shapeLg;
    if (clickable) {
        button(control, card, radius, base, theme::onSurface, alpha);
    } else {
        shape(card, radius, faded(base, alpha));
    }
    if (critical) {
        shape(at(hubMargin + 1, y + 16, 3, height - 32, dx), 1.5f, faded(theme::error, alpha));
    }

    // The picture, or the app's first letter when it sent none.
    const Rect icon = at(hubMargin + notePad, y + notePad, noteIcon, noteIcon, dx);
    if (note.icon) {
        (b.layer ? b.layer->pictures : b.scene.pictures).push_back({icon, 10, note.icon, alpha});
    } else {
        shape(icon, 12, faded(theme::secondaryContainer, alpha));
        label(icon, initial(note.app),
              text(theme::weightBold, theme::onSecondaryContainer, theme::textLg), alpha);
    }

    const float textWidth = hubInner - noteTextX - notePad;
    label(at(hubMargin + noteTextX, y + notePad - 2, textWidth - (toast ? 52 : 26), 16, dx),
          note.app + "  \u00b7  " + note.time + (note.more > 0 ? std::format("  \u00b7  +{} more", note.more) : ""),
          text(theme::weightText, muted ? theme::outline : theme::onSurfaceVariant, theme::textSm),
          alpha, true);
    label(at(hubMargin + noteTextX, y + notePad + 20, textWidth, 20, dx), note.summary,
          text(theme::weightBold, theme::onSurface, noteTitleSize), alpha, true);
    const int lines = bodyLinesShown(note, toast);
    float next = notePad + 42;
    if (lines > 0) {
        TextStyle body = text(theme::weightText, theme::onSurfaceVariant, noteBodySize);
        body.maxLines = lines;
        label(at(hubMargin + noteTextX, y + next, textWidth, lines * noteLine, dx), note.body,
              body, alpha, true);
        next += 2 + lines * noteLine;
    }

    if (!interactive) return height;

    const Control dismiss{ControlKind::NotificationDismiss, std::to_string(note.id)};
    const Rect cross = at(hubMargin + hubInner - notePad - 22, y + notePad - 5, 22, 22, dx);
    button(dismiss, cross, b.pressedRadius(dismiss, 11, theme::shapeXs), base,
           theme::onSurface, alpha);
    label(cross, glyphClose, iconSized(theme::onSurfaceVariant, 14), alpha);
    if (toast) {
        // Silences the app: its toasts stop (it stays in the list, and the list's bell undoes it).
        const Control silence{ControlKind::NotificationMute, note.app};
        const Rect bell = at(hubMargin + hubInner - notePad - 22 - 26, y + notePad - 5, 22, 22, dx);
        button(silence, bell, b.pressedRadius(silence, 11, theme::shapeXs), base, theme::onSurface, alpha);
        label(bell, glyphBellOff, iconSized(theme::onSurfaceVariant, 14), alpha);
    }

    // Up to three buttons side by side, as wide as their labels need.
    float x = noteTextX;
    int shown = 0;
    for (const auto& [key, caption] : note.actions) {
        if (shown++ >= 3) break;
        const float width = std::clamp(static_cast<float>(caption.size()) * 7.0f + 24, 56.0f, 110.0f);
        if (x + width > hubInner - notePad) break;
        const Control action{ControlKind::NotificationAction,
                             std::to_string(note.id) + ":" + key};
        const Rect rect = at(hubMargin + x, y + next + 8, width, noteActions, dx);
        button(action, rect, b.pressedRadius(action, 15, theme::shapeSm),
               theme::secondaryContainer, theme::onSecondaryContainer, alpha);
        label(rect, caption, text(theme::weightBold, theme::onSecondaryContainer, theme::textSm),
              alpha);
        x += width + 6;
    }
    return height;
}

// The notifications, grouped by app: a heading with a mute and a clear button,
// then that app's cards. Scrolls by whole rows.
void HubBuilder::notifications(float y, float alpha, float dx) {
    const NotesView& notes = hub.notes;
    label(at(hubMargin + 6, y, 160, 32, dx),
          notes.silenced ? "Silenced" : notes.history ? "History" : "Notifications",
          text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);

    // Chips along the right: the history switch, and what clears the list.
    const auto chip = [&](const Control& control, float width, float right, const char* caption,
                          theme::Color content) {
        const Rect rect = at(hubMargin + hubInner - right - width, y, width, 32, dx);
        shape(rect, 16, faded(theme::outlineVariant, alpha));  // the outline
        button(control, {rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2}, 15,
               theme::surface, theme::onSurface, alpha);
        label(rect, caption, text(theme::weightText, content), alpha);
    };
    chip({ControlKind::NotificationsHistory}, notes.history || notes.silenced ? 64 : 88, 0,
         notes.history || notes.silenced ? "Back" : "History", theme::onSurfaceVariant);
    const bool anything = notes.silenced ? false : notes.history ? notes.kept > 0 : notes.listed > 0;
    // The muted apps, as a chip that counts them; only while there are any.
    if (!notes.silencedApps.empty() && !notes.history && !notes.silenced) {
        const float right = 88 + 8 + (anything ? 82 + 8 : 0);
        const Rect rect = at(hubMargin + hubInner - right - 52, y, 52, 32, dx);
        const Control silenced{ControlKind::NotificationsSilenced};
        shape(rect, 16, faded(theme::outlineVariant, alpha));
        button(silenced, {rect.x + 1, rect.y + 1, rect.width - 2, rect.height - 2}, 15,
               theme::tertiaryContainer, theme::onTertiaryContainer, alpha);
        label({rect.x + 6, rect.y, 22, rect.height}, glyphBellOff,
              iconSized(theme::onTertiaryContainer, 15), alpha);
        label({rect.x + 26, rect.y, 22, rect.height}, std::to_string(notes.silencedApps.size()),
              text(theme::weightBold, theme::onTertiaryContainer), alpha);
    }
    if (notes.silenced) {
        silencedList(y + 40, alpha, dx);
        return;
    }
    if (anything) {
        chip({ControlKind::NotificationsClear}, notes.history ? 64 : 82,
             (notes.history ? 64 : 88) + 8, notes.history ? "Clear" : "Clear all",
             theme::onSurfaceVariant);
    }

    const float top = y + 40;
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect area = at(hubMargin, top, hubInner, room, dx);
    b.scene.hits.push_back({area, {ControlKind::NotificationList}});

    if (notes.items.empty()) {
        const float middle = area.y + area.height / 2;
        label({area.x, middle - 40, area.width, 44}, hub.dnd ? glyphBellOff : glyphBell,
              iconSized(theme::outline, 40), alpha);
        label({area.x, middle + 8, area.width, 20}, notes.history ? "Nothing dismissed" : "No notifications",
              text(theme::weightText, theme::onSurfaceVariant), alpha);
        return;
    }

    // Rows in order: for each app a heading, then its cards.
    struct Row {
        const NotificationView* note;  // nullptr for a heading
        const std::string* app;
        std::size_t count;
        float height;
    };
    std::vector<Row> rows;
    std::vector<const std::string*> apps;
    for (const NotificationView& note : notes.items) {
        if (std::ranges::none_of(apps, [&](const std::string* app) { return *app == note.app; }))
            apps.push_back(&note.app);
    }
    for (const std::string* app : apps) {
        std::size_t count = 0;
        for (const NotificationView& note : notes.items) count += note.app == *app;
        rows.push_back({nullptr, app, count, noteGroup + 4});
        const bool folded = count > 1 && notes.folded.contains(*app);
        bool first = true;
        for (const NotificationView& note : notes.items) {
            if (note.app != *app) continue;
            if (folded && !first) break;  // only the newest of a folded group
            first = false;
            rows.push_back({&note, app, count, noteHeight(note, false, !notes.history) + noteGap});
        }
    }
    // The first row that, with everything after it, still fits.
    std::size_t last = rows.size();
    for (float used = 0; last > 0 && used + rows[last - 1].height <= room + noteGap;) {
        used += rows[--last].height;
    }
    b.scene.hiddenNotes = static_cast<int>(last);
    const std::size_t first = std::min(static_cast<std::size_t>(std::max(0, notes.scroll)), last);

    float used = 0;
    for (std::size_t i = first; i < rows.size(); ++i) {
        const Row& row = rows[i];
        if (used + row.height > room + noteGap) break;
        // A heading is not drawn alone at the foot of the list.
        if (!row.note && i + 1 < rows.size() &&
            used + row.height + rows[i + 1].height > room + noteGap)
            break;
        const float rowY = top + used;
        if (!row.note) {
            const bool muted = notes.muted.contains(*row.app);
            const bool foldable = row.count > 1;
            const bool folded = foldable && notes.folded.contains(*row.app);
            float headX = hubMargin + 6;
            if (foldable) {
                // The whole heading folds the group up or opens it.
                const Control fold{ControlKind::NotificationGroup, *row.app};
                b.scene.hits.push_back({at(hubMargin, rowY, hubInner - 68, noteGroup, dx), fold});
                label(at(headX, rowY, 20, noteGroup, dx), folded ? glyphChevronRight : glyphChevronDown,
                      iconSized(theme::onSurfaceVariant, 16), alpha);
                headX += 20;
            }
            label(at(headX, rowY, hubMargin + hubInner - 68 - headX, noteGroup, dx),
                  *row.app + (row.count > 1 ? std::format("  ({})", row.count) : ""),
                  text(theme::weightBold, muted ? theme::outline : theme::onSurfaceVariant,
                       theme::textSm),
                  alpha, true);
            if (!notes.history) {
                const Control mute{ControlKind::NotificationMute, *row.app};
                const Rect bell = at(hubMargin + hubInner - 60, rowY + 2, 26, 26, dx);
                button(mute, bell, b.pressedRadius(mute, 13, theme::shapeXs),
                       muted ? theme::tertiaryContainer : theme::surface,
                       muted ? theme::onTertiaryContainer : theme::onSurface, alpha);
                label(bell, muted ? glyphBellOff : glyphBell,
                      iconSized(muted ? theme::onTertiaryContainer : theme::onSurfaceVariant, 15),
                      alpha);
                const Control clear{ControlKind::NotificationGroupClear, *row.app};
                const Rect cross = at(hubMargin + hubInner - 30, rowY + 2, 26, 26, dx);
                button(clear, cross, b.pressedRadius(clear, 13, theme::shapeXs), theme::surface,
                       theme::onSurface, alpha);
                label(cross, glyphClose, iconSized(theme::onSurfaceVariant, 15), alpha);
            }
        } else {
            noteCard(rowY, *row.note, false, !notes.history, notes.muted.contains(*row.app),
                     alpha, dx);
        }
        used += row.height;
    }
}

// The muted apps, one row each with a button that lets it speak again.
void HubBuilder::silencedList(float top, float alpha, float dx) {
    const NotesView& notes = hub.notes;
    constexpr float rowHeight = 44;
    const float room = std::max(0.0f, height - top - hubMargin);
    const Rect area = at(hubMargin, top, hubInner, room, dx);
    b.scene.hits.push_back({area, {ControlKind::NotificationList}});
    const std::size_t fit = std::max<std::size_t>(1, static_cast<std::size_t>(room / rowHeight));
    const std::size_t total = notes.silencedApps.size();
    b.scene.hiddenNotes = static_cast<int>(total > fit ? total - fit : 0);
    const std::size_t first = std::min(static_cast<std::size_t>(std::max(0, notes.scroll)),
                                       static_cast<std::size_t>(b.scene.hiddenNotes));
    for (std::size_t i = first; i < total && i - first < fit; ++i) {
        const std::string& app = notes.silencedApps[i];
        const float rowY = top + static_cast<float>(i - first) * rowHeight;
        shape(at(hubMargin, rowY, hubInner, rowHeight - 6, dx), 14,
              faded(theme::surfaceContainerHigh, alpha));
        label(at(hubMargin + 12, rowY, 24, rowHeight - 6, dx), glyphBellOff,
              iconSized(theme::onSurfaceVariant, 16), alpha);
        label(at(hubMargin + 42, rowY, hubInner - 42 - 100, rowHeight - 6, dx), app,
              text(theme::weightBold, theme::onSurface, theme::textSm), alpha, true);
        const Control unmute{ControlKind::NotificationMute, app};
        const Rect pill = at(hubMargin + hubInner - 92, rowY + 5, 82, rowHeight - 16, dx);
        button(unmute, pill, b.pressedRadius(unmute, (rowHeight - 16) / 2, theme::shapeXs),
               theme::primaryContainer, theme::onPrimaryContainer, alpha);
        label(pill, "Unmute", text(theme::weightText, theme::onPrimaryContainer, theme::textSm),
              alpha);
    }
}

void HubBuilder::toastStack(const ToastState& toasts) {
    layerTo(nullptr);
    // Each card is laid out top down, as a card always reads; for a bottom bar
    // the stack as a whole sits at the bottom, newest nearest the bar.
    std::vector<const ToastCard*> order;
    for (const ToastCard& toast : toasts.cards) order.push_back(&toast);
    if (toasts.atBottom) std::ranges::reverse(order);
    float total = 0;
    for (const ToastCard* toast : order) {
        total += (noteHeight(toast->note, true, true) + noteGap) * clamp01(toast->present);
    }
    // The stack starts at the surface's top edge, or ends at its bottom edge.
    float y = toasts.atBottom ? std::max(0.0f, height - total + noteGap) : 0;
    for (const ToastCard* toast : order) {
        const float present = clamp01(toast->present);
        const float cardHeight = noteHeight(toast->note, true, true);
        // The area a click may land on, for the surface's input region.
        b.scene.pills.push_back({originX + hubMargin, originY + y, hubInner, cardHeight * present});
        // A toast slides in from the edge and fades.
        noteCard(y, toast->note, true, true, false, present, (1 - present) * 48);
        y += (cardHeight + noteGap) * present;
    }
}

}  // namespace drawing

Scene layoutToasts(float width, float height, const ToastState& toasts, const Interaction& ui) {
    (void)width;
    HubState shell;
    shell.slide = 1;  // the card column sits where the panel's would
    HubBuilder builder{shell, ui, height};
    builder.toastStack(toasts);
    return std::move(builder.b.scene);
}
