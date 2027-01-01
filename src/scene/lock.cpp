// The lock screen and the login screen.
#include "builder.hpp"

using namespace drawing;

namespace {

// Who logs in, as a badge 72 across.
void avatar(Builder& b, float cx, float cy, const std::string& user, float alpha) {
    // The avatar: two rounded squares, one turned by 45 degrees, make a soft scalloped
    // shape. Shapes cannot be rotated, so the turned one is stacked from thin strips.
    const theme::Color fill = faded(theme::primaryContainer, alpha);
    b.shapeOnScreen({cx - 28, cy - 28, 56, 56}, 18, fill);
    constexpr float half = 28, corner = 18;
    const float diagonal = (half - corner) * 1.41421356f;  // from the middle to a corner of the inner square
    for (float y = -(diagonal + corner); y < diagonal + corner; y += 1.0f) {
        float reach = 0;
        for (float py = -diagonal; py <= diagonal; py += 0.5f) {
            const float dy = y + 0.5f - py;
            if (std::abs(dy) >= corner) continue;
            reach = std::max(reach, (diagonal - std::abs(py)) + std::sqrt(corner * corner - dy * dy));
        }
        if (reach > 0.5f) b.shapeOnScreen({cx - reach, cy + y, reach * 2, 1.5f}, 0, fill);
    }
    std::string initials;
    for (std::size_t i = 0; i < user.size() && initials.size() < 2; ++i) {
        if ((static_cast<unsigned char>(user[i]) & 0xc0) == 0x80) continue;
        initials += static_cast<char>(std::toupper(static_cast<unsigned char>(user[i])));
    }
    b.label({cx - 36, cy - 36, 72, 72}, initials.empty() ? glyphAccount : initials,
            initials.empty() ? iconSized(theme::onPrimaryContainer, 32)
                             : text(theme::weightBold, theme::onPrimaryContainer, 22), alpha);
}

}  // namespace

Scene layoutGreeter(float width, float height, const GreeterState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float alpha = clamp01(state.present * 1.3f), lift = (1 - clamp01(state.present)) * 24;
    constexpr float margin = 56, columnWidth = 420, gap = 14;
    const auto measure = [&](const std::string& content, const TextStyle& style) {
        return state.measure ? state.measure(content, style) : static_cast<float>(content.size()) * 7.0f;
    };
    // The wallpaper, then a veil that keeps everything readable over it.
    b.scene.shapes.push_back({{0, 0, width, height}, 0.0f, theme::surface});
    if (state.backdrop) b.scene.pictures.push_back({{0, 0, width, height}, 0, state.backdrop, state.fade, true});
    b.scene.hits.push_back({{0, 0, width, height}, {ControlKind::Panel}});
    b.layer = &b.scene.list;
    b.shapeOnScreen({0, 0, width, height}, 0, faded(theme::surface, 0.45f));

    // The clock, as on the lock screen.
    {
        const float size = std::min(height * 0.14f, 150.0f), line = 1.25f * size, inner = 2 * line - 0.36f * size;
        const float top = (height - (inner + 4 + 27.5f)) / 2 + lift, wide = std::max(200.0f, width * 0.4f);
        const auto row = [&](float centre, float tall, const std::string& content, const TextStyle& style) {
            b.label({margin, centre - tall / 2, wide, tall}, content, style, alpha, true);
        };
        row(top + line / 2 - 0.05f * size, line, state.hours, text(theme::weightBold, theme::onSurface, static_cast<int>(size)));
        row(top + (line - 0.36f * size) + line / 2 - 0.05f * size, line, state.minutes, text(theme::weightBold, theme::primary, static_cast<int>(size)));
        row(top + inner + 4 + 14, 27.5f, state.date, text(theme::weightText, theme::onSurface, 22));
    }

    // The card: who, a word about how it goes, and the field.
    const float x = std::round(std::max(margin / 2, width - margin - columnWidth));
    const bool hasNote = !state.note.empty();
    const float cardHeight = 20 + 72 + 8 + 32 + (hasNote ? 6 + 18 : 0) + 16 + 52 + 20, rowHeight = 52, powerHeight = 44;
    const float total = cardHeight + gap + rowHeight + gap + powerHeight;
    const Rect card{std::round(x + state.shake), std::round((height - total) / 2 + lift), columnWidth, cardHeight};
    b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.92f * alpha));
    avatar(b, card.x + columnWidth / 2, card.y + 20 + 36, state.user, alpha);

    // The name is a button that opens the list of people.
    const std::string name = state.user.empty() ? "Someone else" : state.user;
    const TextStyle nameStyle = text(theme::weightBold, theme::onSurface, 20);
    const float nameWidth = std::min(measure(name, nameStyle) + 2, columnWidth - 120);
    const Control who{ControlKind::GreeterAccounts};
    const Rect nameBox{card.x + (columnWidth - nameWidth - 56) / 2, card.y + 100, nameWidth + 56, 32};
    b.buttonOnScreen(who, nameBox, 16, faded(theme::surfaceContainerHighest, state.accountsOpen ? alpha : 0.0f), theme::onSurface);
    b.label({nameBox.x + 16, nameBox.y, nameWidth, 32}, name, nameStyle, alpha, true);
    b.label({nameBox.x + 16 + nameWidth + 6, nameBox.y, 20, 32}, state.accountsOpen ? "\U000F0143" : "\U000F0140", iconSized(theme::onSurfaceVariant, 18), alpha);
    if (hasNote)
        b.label({card.x + 20, nameBox.y + 32 + 6, columnWidth - 40, 18}, state.note,
                text(theme::weightText, state.bad ? theme::error : theme::onSurfaceVariant, theme::textMd), alpha);

    const Rect field{card.x + 20, card.y + cardHeight - 20 - 52, columnWidth - 40, 52};
    b.shapeOnScreen(field, 26, faded(state.bad ? theme::error : theme::primary, alpha));
    b.shapeOnScreen({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 24, faded(theme::surfaceContainerHighest, alpha));
    b.label({field.x + 8, field.y, 36, field.height}, !state.visible ? glyphLock : state.asksName ? glyphAccount : "\U000F0306", iconSized(theme::onSurfaceVariant, 18), alpha);
    constexpr float textLeft = 8 + 36 + 2;
    const float room = field.width - textLeft - 56 - (state.capsLock ? 48 : 0);
    if (state.typed == 0) {
        b.shapeOnScreen({field.x + textLeft, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
        b.label({field.x + textLeft + 4, field.y, room, field.height}, state.placeholder, text(theme::weightText, theme::onSurfaceVariant, 16), alpha, true);
    } else if (state.visible) {
        const TextStyle style = text(theme::weightText, theme::onSurface, 16);
        const float wide = std::min(measure(state.text, style), room);
        b.label({field.x + textLeft, field.y, room, field.height}, state.text, style, alpha, true);
        b.shapeOnScreen({field.x + textLeft + wide + 2, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
    } else {
        const int shown = std::min(state.typed, static_cast<int>(room / 15));
        for (int i = 0; i < shown; ++i)
            b.shapeOnScreen({field.x + textLeft + 1 + static_cast<float>(i) * 15, field.y + (field.height - 13) / 2, 13, 13}, 6.5f, faded(theme::onSurface, alpha));
    }
    const Rect submit{field.x + field.width - 6 - 40, field.y + 6, 40, 40};
    const Control go{ControlKind::LockSubmit};
    b.buttonOnScreen(go, submit, b.pressedRadius(go, 20, theme::shapeSm), faded(theme::primary, alpha), theme::onPrimary);
    b.label(submit, "\U000F0054", iconSized(theme::onPrimary, 20), alpha);
    if (state.capsLock) b.label({submit.x - 52, field.y, 48, field.height}, "CAPS", text(theme::weightBold, theme::tertiary, theme::textSm), alpha);

    // What is started.
    const Rect session{x, card.y + cardHeight + gap, columnWidth, rowHeight};
    const Control which{ControlKind::GreeterSessions};
    b.buttonOnScreen(which, session, b.pressedRadius(which, 26, theme::shapeMd), faded(theme::surfaceContainerHigh, 0.92f * alpha), theme::onSurface);
    b.label({session.x + 16, session.y, 24, rowHeight}, "\U000F0379", iconSized(theme::primary, 20), alpha);
    b.label({session.x + 50, session.y, 70, rowHeight}, "Session", text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);
    b.label({session.x + 120, session.y, columnWidth - 170, rowHeight}, state.session, text(theme::weightBold, theme::onSurface, theme::textMd), alpha, true);
    b.label({session.x + columnWidth - 42, session.y, 24, rowHeight}, state.sessionsOpen ? "\U000F0143" : "\U000F0140", iconSized(theme::onSurfaceVariant, 20), alpha);

    // The machine: the first click asks, the second does it.
    static const struct { const char *id, *glyph, *name, *ask; } machine[3] = {{"suspend", "\U000F04B2", "Sleep", "Sleep?"},
                                                                              {"reboot", "\U000F0709", "Restart", "Restart?"},
                                                                              {"poweroff", "\U000F0425", "Shut down", "Shut down?"}};
    const float third = (columnWidth - 2 * 4) / 3;
    for (int i = 0; i < 3; ++i) {
        const Rect rect{x + static_cast<float>(i) * (third + 4), session.y + rowHeight + gap, third, powerHeight};
        const Control control{ControlKind::PowerAction, machine[i].id};
        const float asked = clamp01(state.armed[static_cast<std::size_t>(i)]);
        const float outer = 22, near = lerp(8.0f, 22.0f, asked);
        const theme::Color fill = theme::mix(theme::surfaceContainerHigh, theme::errorContainer, asked);
        const theme::Color ink = asked > 0.5f ? theme::onErrorContainer : theme::onSurface;
        b.buttonOnScreen(control, rect, Radii{i == 0 ? outer : near, i == 2 ? outer : near, i == 2 ? outer : near, i == 0 ? outer : near}, faded(fill, lerp(0.92f, 1.0f, asked) * alpha), ink);
        const std::string label = asked > 0.5f ? machine[i].ask : machine[i].name;
        const TextStyle style = text(theme::weightBold, ink, theme::textMd);
        const float wide = measure(label, style) + 2, from = rect.x + (rect.width - wide - 24) / 2;
        b.label({from, rect.y, 18, powerHeight}, machine[i].glyph, iconSized(ink, 16), alpha);
        b.label({from + 24, rect.y, wide, powerHeight}, label, style, alpha, true);
    }
    if (state.preview)
        b.label({x, session.y + rowHeight + gap + powerHeight + 12, columnWidth, 18}, "Preview \u00b7 any password works, \u201cwrong\u201d does not \u00b7 Esc leaves",
                text(theme::weightText, theme::onSurface, theme::textSm), alpha);

    // The open list, over everything.
    if (!state.items.empty()) {
        b.layer = &b.scene.top;
        const int count = static_cast<int>(state.items.size()), shown = std::min(count, greeterRows);
        const float itemHeight = 42, pad = 6, tall = static_cast<float>(shown) * (itemHeight + 2) - 2 + 2 * pad;
        const float wide = state.accountsOpen ? 300.0f : columnWidth;
        Rect box{state.accountsOpen ? card.x + (columnWidth - wide) / 2 : x, state.accountsOpen ? nameBox.y + 36 : session.y + rowHeight + 6, wide, tall};
        if (box.y + tall > height - 12) box.y = std::max(12.0f, (state.accountsOpen ? nameBox.y : session.y) - 6 - tall);
        b.shapeOnScreen({box.x - 1, box.y - 1, box.width + 2, box.height + 2}, theme::shapeLg + 1, theme::outlineVariant);
        b.shapeOnScreen(box, theme::shapeLg, theme::surfaceContainerHighest);
        b.scene.hits.push_back({box, {ControlKind::Panel}});
        const int first = std::clamp(state.first, 0, count - shown);
        for (int i = 0; i < shown; ++i) {
            const int at = first + i;
            const Rect row{box.x + pad, box.y + pad + static_cast<float>(i) * (itemHeight + 2), box.width - 2 * pad - (count > shown ? 8 : 0), itemHeight};
            const Control control{ControlKind::GreeterItem, std::to_string(at)};
            const bool on = at == state.chosen, marked = at == state.cursor;
            const theme::Color ink = on ? theme::onSecondaryContainer : theme::onSurface;
            b.buttonOnScreen(control, row, theme::shapeMd, on ? theme::secondaryContainer : marked ? theme::mix(theme::surfaceContainerHighest, theme::onSurface, 0.1f) : theme::surfaceContainerHighest, ink);
            b.label({row.x + 14, row.y, row.width - 48, itemHeight}, state.items[static_cast<std::size_t>(at)], text(theme::weightBold, ink, theme::textMd), 1, true);
            if (on) b.label({row.x + row.width - 32, row.y, 20, itemHeight}, "\U000F012C", iconSized(ink, 16), 1);
        }
        if (count > shown) {
            const float track = tall - 2 * pad, thumb = track * static_cast<float>(shown) / static_cast<float>(count);
            b.shapeOnScreen({box.x + box.width - pad - 4, box.y + pad + (track - thumb) * static_cast<float>(first) / static_cast<float>(count - shown), 4, thumb}, 2, theme::outline);
        }
    }
    return b.scene;
}

// The lock screen, laid out like bar-new's lock/LockSurface.qml (the numbers are taken from
// it): the clock, date and greeting on the left, status pills at the top right, a column of
// cards at the right (who is logging in, what is playing, what arrived) centred on the
// screen's height, and the session buttons in the bottom left corner.
Scene layoutLock(float width, float height, const LockState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float alpha = clamp01(state.present * 1.3f);
    const float lift = (1 - clamp01(state.present)) * 24;  // the contents rise into place
    constexpr float margin = 56;
    const auto measure = [&](const std::string& content, const TextStyle& style) {
        return state.measure ? state.measure(content, style) : static_cast<float>(content.size()) * 7.0f;
    };
    const auto utf8 = [](char32_t code) {
        std::string out;
        out += static_cast<char>(0xF0 | (code >> 18));
        out += static_cast<char>(0x80 | ((code >> 12) & 0x3F));
        out += static_cast<char>(0x80 | ((code >> 6) & 0x3F));
        out += static_cast<char>(0x80 | (code & 0x3F));
        return out;
    };

    // The clock: hours over minutes, then the date and a greeting, the block centred on the
    // screen's height. A line of text is 1.25 times its size tall, and the two clock lines
    // overlap by 0.36 of it, as in bar-new.
    {
        const float size = std::min(height * 0.14f, 150.0f);
        const float line = 1.25f * size;
        const float inner = 2 * line - 0.36f * size;
        constexpr float dateHeight = 27.5f, greetingHeight = 20.0f;
        const float top = (height - (inner + 4 + dateHeight + greetingHeight)) / 2 + lift;
        const float boxWidth = std::max(200.0f, width * 0.4f);
        const auto row = [&](float centre, float boxHeight, const std::string& content, const TextStyle& style) {
            b.label({margin, centre - boxHeight / 2, boxWidth, boxHeight}, content, style, alpha, true);
        };
        // The digits sit a little above the middle of their line.
        row(top + line / 2 - 0.05f * size, line, state.hours,
            text(theme::weightBold, theme::onSurface, static_cast<int>(size)));
        row(top + (line - 0.36f * size) + line / 2 - 0.05f * size, line, state.minutes,
            text(theme::weightBold, theme::primary, static_cast<int>(size)));
        row(top + inner + 4 + dateHeight / 2, dateHeight, state.date, text(theme::weightText, theme::onSurface, 22));
        row(top + inner + 4 + dateHeight + greetingHeight / 2, greetingHeight, state.greeting,
            text(theme::weightText, theme::onSurfaceVariant, theme::textLg));
    }

    // The pills at the top right: battery, Wi-Fi and the connected Bluetooth device. They are
    // 40 tall and 12 + 22 + 6 + the text + 14 wide.
    {
        struct Chip {
            std::string glyph;
            theme::Color color;
            std::string content;
        };
        std::vector<Chip> chips;
        if (state.hasBattery) {
            // Battery-outline when empty, then battery-10 to battery-90 and the full one.
            const int step = std::clamp(static_cast<int>(std::lround(state.battery / 10.0)), 0, 10);
            const char32_t glyph = state.charging ? 0xF0084
                                   : step == 0    ? 0xF008E
                                                  : 0xF0079 + static_cast<char32_t>(step >= 10 ? 0 : step);
            chips.push_back({utf8(glyph),
                             state.charging ? theme::tnGreen : state.battery <= 15 ? theme::error : theme::onSurface,
                             std::to_string(state.battery) + "%"});
        }
        chips.push_back(state.wifi.empty() ? Chip{utf8(0xF05AA), theme::onSurfaceVariant, "Offline"}
                                           : Chip{utf8(0xF05A9), theme::onSurface, state.wifi});
        if (!state.bluetooth.empty()) chips.push_back({utf8(0xF00AF), theme::primary, state.bluetooth});
        const TextStyle chipText = text(theme::weightText, theme::onSurface, theme::textMd);
        float right = width - margin;
        for (auto it = chips.rbegin(); it != chips.rend(); ++it) {
            const float textWidth = std::min(measure(it->content, chipText), 200.0f);
            const float chipWidth = 12 + 22 + 6 + textWidth + 14;
            const Rect chip{std::round(right - chipWidth), 28.0f + lift, std::round(chipWidth), 40};
            b.shapeOnScreen(chip, 20, faded(theme::surfaceContainerHigh, 0.82f * alpha));
            b.label({chip.x + 12, chip.y, 22, chip.height}, it->glyph, iconSized(it->color, 18), alpha);
            b.label({chip.x + 12 + 22 + 6, chip.y, textWidth + 2, chip.height}, it->content, chipText, alpha, true);
            right = chip.x - 8;
        }
    }

    // The weather at the top left, on the picture itself: a large icon and the temperature, a thin
    // line, then what the sky does and today's high, low and what it feels like.
    if (state.weather.shown) {
        const WeatherView& sky = state.weather;
        const TextStyle big = text(theme::weightBold, theme::onSurface, 30);
        const TextStyle words = text(theme::weightBold, theme::onSurface, theme::textLg);
        const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textMd);
        std::string detail;
        if (!sky.days.empty()) detail = "H " + sky.days.front().high + "  L " + sky.days.front().low;
        detail += (detail.empty() ? "" : "  \u00b7  ") + std::string("feels ") + sky.feelsShort;
        if (!sky.place.empty()) detail += "  \u00b7  " + sky.place;
        const float x = margin, y = 22.0f + lift, h = 64;
        b.label({x, y, 56, h}, sky.glyph, iconSized(theme::primary, 52), alpha);
        const float bigWidth = std::ceil(measure(sky.temperature, big));
        const float tx = x + 56 + 18;
        b.label({tx, y, bigWidth + 4, h}, sky.temperature, big, alpha, true);
        const float lineX = tx + bigWidth + 18;
        b.shapeOnScreen({lineX, y + 14, 1.5f, h - 28}, 0.75f, faded(theme::outlineVariant, alpha));
        const float wx = lineX + 1.5f + 16;
        const float wordsWidth = std::min(320.0f, std::max(measure(sky.words, words), measure(detail, small)) + 4);
        b.label({wx, y + 11, wordsWidth, 22}, sky.words, words, alpha, true);
        b.label({wx, y + 34, wordsWidth, 18}, detail, small, alpha, true);
    }

    // ---- The column of cards ----------------------------------------------------------------
    constexpr float columnWidth = 420, gap = 14;
    constexpr float lyricsArea = 132;  // what the lyrics add under the controls
    const float playerHeight = 196 + (state.lyricsOn ? lyricsArea : 0.0f);
    const float columnX = width - margin - columnWidth;
    const bool wrong = state.status == LockState::Status::Wrong;
    const bool checking = state.status == LockState::Status::Checking;
    const bool hasNote = wrong || checking;

    // How tall the notifications card is: a heading, then up to three rows 18 apart.
    struct Row {
        const LockNote* note;
        float height;
        bool picture;
    };
    std::vector<Row> rows;
    float notesHeight = 146;
    std::size_t hidden = 0;
    {
        float content = 20 + 18 + 72;
        if (!state.notes.empty()) {
            content = 20;
            for (std::size_t i = 0; i < state.notes.size() && rows.size() < 3; ++i) {
                const LockNote& note = state.notes[i];
                const bool picture = note.icon != nullptr;
                const float textHeight = 15 + 1 + 19 + (note.body.empty() ? 0 : 1 + 16);
                rows.push_back({&note, std::max(picture ? 44.0f : 0.0f, textHeight), picture});
                content += 18 + rows.back().height;
            }
            hidden = state.notes.size() - rows.size();
            if (hidden > 0) content += 18 + 16;
        }
        notesHeight = std::min(300.0f, content + 36);
    }
    // The login card: 20 around an avatar block (72, 8, the name 25, and a note of 16 if there
    // is one) and the 52 tall field, 18 apart.
    const float loginHeight = 20 + 72 + 8 + 25 + (hasNote ? 8 + 16 : 0) + 18 + 52 + 20;
    const bool hasPlayer = state.media.available;
    const float total = loginHeight + (hasPlayer ? gap + playerHeight : 0) + gap + notesHeight;
    float next = std::max(88.0f, (height - total) / 2) + lift;

    // Who is logging in, and the password.
    const Rect login{std::round(columnX + state.shake), std::round(next), columnWidth, loginHeight};
    b.shapeOnScreen(login, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.88f * alpha));
    b.scene.pills.push_back(login);
    avatar(b, login.x + columnWidth / 2, login.y + 20 + 36, state.user, alpha);
    const float nameTop = login.y + 20 + 72 + 8;
    b.label({login.x + 20, nameTop, columnWidth - 40, 25}, state.user, text(theme::weightBold, theme::onSurface, 20),
            alpha);
    if (hasNote)
        b.label({login.x + 20, nameTop + 25 + 8, columnWidth - 40, 16}, checking ? "Checking…" : "Wrong password",
                text(theme::weightText, wrong ? theme::error : theme::onSurfaceVariant, theme::textMd), alpha);

    const Rect field{login.x + 20, login.y + loginHeight - 20 - 52, columnWidth - 40, 52};
    b.shapeOnScreen(field, 26, faded(wrong ? theme::error : theme::primary, alpha));  // the 2 px border
    b.shapeOnScreen({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 24,
                    faded(theme::surfaceContainerHighest, alpha));
    b.label({field.x + 8, field.y, 36, field.height}, glyphLock, iconSized(theme::onSurfaceVariant, 18), alpha);
    constexpr float textLeft = 8 + 36 + 2;  // the text starts after the lock icon
    if (state.typed == 0) {
        b.shapeOnScreen({field.x + textLeft, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
        b.label({field.x + textLeft, field.y, field.width - textLeft - 56, field.height}, "Password",
                text(theme::weightText, theme::onSurfaceVariant, 18), alpha, true);
    } else {
        // One dot per character, 13 across and 15 apart as the bullet is in bar-new; a long
        // password shows the first ones.
        const int shown = std::min(state.typed, 12);
        for (int i = 0; i < shown; ++i)
            b.shapeOnScreen({field.x + textLeft + 1 + static_cast<float>(i) * 15, field.y + (field.height - 13) / 2, 13, 13},
                            6.5f, faded(theme::onSurface, alpha));
    }
    const Rect submit{field.x + field.width - 6 - 40, field.y + 6, 40, 40};
    const Control submitControl{ControlKind::LockSubmit};
    b.buttonOnScreen(submitControl, submit, b.pressedRadius(submitControl, 20, theme::shapeSm),
                     faded(theme::primary, alpha), theme::onPrimary);
    b.label(submit, utf8(0xF0054), iconSized(theme::onPrimary, 20), alpha);
    if (state.capsLock)
        b.label({submit.x - 64, field.y, 60, field.height}, "CAPS", text(theme::weightBold, theme::tertiary, theme::textSm),
                alpha);
    next = login.y + loginHeight + gap;

    // What is playing: the cover blurred behind, the controls and a wavy progress line.
    if (hasPlayer) {
        const MediaState& now = state.media;
        const Rect card{std::round(columnX), std::round(next), columnWidth, playerHeight};
        const theme::Color accent = state.tint ? state.tint->accent : theme::primary;
        const theme::Color onAccent = state.tint ? state.tint->base : theme::onPrimary;
        const theme::Color shade = state.tint ? state.tint->base : theme::surfaceContainerHigh;
        b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.88f * alpha));
        // Pictures come after a layer's shapes, so the blurred cover has a layer of its own and
        // what lies over it another.
        b.layer = &b.scene.status;
        if (state.blurred) b.layer->pictures.push_back({card, theme::shapeXl, state.blurred, alpha, true});
        b.layer = &b.scene.deviceList;
        b.shapeOnScreen(card, theme::shapeXl, faded(shade, (state.blurred ? 0.64f : 0.0f) * alpha));

        const Rect cover{card.x + 20, card.y + 20, 104, 104};
        if (now.art) {
            b.layer->pictures.push_back({cover, theme::shapeLg, now.art, alpha});
        } else {
            b.shapeOnScreen(cover, theme::shapeLg, faded(theme::primaryContainer, alpha));
            b.label(cover, theme::glyphMusic, iconSized(theme::onPrimaryContainer, 40), alpha);
        }
        const float textX = card.x + 138;
        const float textWidth = card.width - 138 - 20;
        b.label({textX, card.y + 22, textWidth, 25}, now.title.empty() ? "Nothing playing" : now.title,
                text(theme::weightBold, theme::onSurface, 20), alpha, true);
        b.label({textX, card.y + 22 + 25 + 3, textWidth, 16}, now.artist, text(theme::weightText, accent, theme::textMd),
                alpha, true);

        // Previous, play or pause and next, 4 apart, in the row at the cover's foot.
        const float rowY = card.y + 20 + 104 - 42 + 21;
        const auto transport = [&](ControlKind kind, float left, float size, bool enabled, theme::Color fill,
                                   theme::Color ink, const std::string& glyph, int glyphSize, float radius) {
            const Rect rect{left, rowY - size / 2, size, size};
            const Control control{kind};
            if (enabled) {
                b.buttonOnScreen(control, rect, b.pressedRadius(control, radius, theme::shapeSm), faded(fill, alpha), ink);
                b.label(rect, glyph, iconSized(ink, glyphSize), alpha);
            } else {
                b.label(rect, glyph, iconSized(ink, glyphSize), alpha * 0.38f);
            }
        };
        const theme::Color none{0, 0, 0, 0};
        transport(ControlKind::Previous, textX, 38, now.canPrevious, none, theme::onSurface, theme::glyphPrev, 18, 19);
        transport(ControlKind::Play, textX + 38 + 4, 42, now.canToggle, accent, onAccent,
                  now.playing ? theme::glyphPause : theme::glyphPlay, 20, lerp(14.0f, 21.0f, clamp01(ui.playing())));
        transport(ControlKind::Next, textX + 38 + 4 + 42 + 4, 38, now.canNext, none, theme::onSurface, theme::glyphNext, 18,
                  19);

        // The progress: the part played waves while the music plays, the rest is a plain line.
        const float lineX = card.x + 20, lineWidth = columnWidth - 40, lineY = card.y + 140 + 10;
        const bool known = now.length > 0;
        const float fraction = known ? static_cast<float>(std::clamp(now.position / now.length, 0.0, 1.0)) : 0.0f;
        constexpr float thickness = 4, edge = thickness / 2, wavelength = 22;
        const float tip = std::clamp(lineWidth * fraction, edge, lineWidth - edge);
        const float amplitude = 3.0f * clamp01(ui.playing());
        b.shapeOnScreen({lineX + tip - edge, lineY - edge, lineWidth - tip + edge, thickness}, edge,
                        faded(theme::outlineVariant, alpha));
        // The ends are round, so the line runs between the centres of its end caps.
        b.waves().push_back({lineX + edge, lineY, tip - edge, amplitude, wavelength,
                             state.phase * 2.12f + lineX / wavelength * 6.2831853f, thickness,
                             faded(accent, alpha)});
        const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
        const float timesY = card.y + 162 + 7.5f;
        const std::string played = duration(now.position), whole = known ? duration(now.length) : "--:--";
        b.label({lineX, timesY - 8, 80, 16}, played, small, alpha, true);
        const float wholeWidth = measure(whole, small);
        b.label({lineX + lineWidth - wholeWidth - 1, timesY - 8, wholeWidth + 2, 16}, whole, small, alpha, true);
        if (state.lyricsOn && state.lyricRows && state.lyricRows->size() == state.lyrics.lines->text.size()) {
            // The sung line sits a little above the middle of the area; the others fade away
            // with their distance, and the ones at the edges fade out instead of being cut.
            const LyricLines& lines = *state.lyrics.lines;
            const auto count = static_cast<int>(lines.text.size());
            constexpr float smallRow = 19, bigRow = 30, pad = 10;
            constexpr float romanSmallRow = 18, romanBigRow = 20;
            const Rect area{card.x + 20, card.y + 196 - 6, lockLyricWidth, lyricsArea - 20};
            const bool synced = lines.synced;
            const float position = synced ? ui.lyricPosition() : 0.0f;
            std::vector<float> top(static_cast<std::size_t>(count) + 1, 0.0f), tall(static_cast<std::size_t>(count));
            for (int i = 0; i < count; ++i) {
                const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
                const float small = static_cast<float>(rows.small) * smallRow + romanRoom(rows.romanSmall, romanSmallRow) + pad;
                const float big = static_cast<float>(rows.large) * bigRow + romanRoom(rows.romanLarge, romanBigRow) + pad;
                const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
                tall[static_cast<std::size_t>(i)] = small + near * (big - small);
                top[static_cast<std::size_t>(i) + 1] = top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)];
            }
            const float at = std::clamp(position, 0.0f, static_cast<float>(count - 1));
            const int first = static_cast<int>(std::floor(at));
            const int second = std::min(first + 1, count - 1);
            const float mix = at - static_cast<float>(first);
            const auto middle = [&](int i) {
                return top[static_cast<std::size_t>(i)] + tall[static_cast<std::size_t>(i)] / 2;
            };
            const float furthest = std::max(0.0f, top[static_cast<std::size_t>(count)] - area.height);
            const auto start = [&](int i) { return std::min(middle(i) - area.height * 0.4f, top[static_cast<std::size_t>(i)]); };
            const float offset = synced ? std::clamp(lerp(start(first), start(second), mix), 0.0f, furthest)
                                        : 0.0f;
            const int nearest = synced ? static_cast<int>(std::lround(position)) : -1;
            for (int i = 0; i < count; ++i) {
                const float y = area.y + top[static_cast<std::size_t>(i)] - offset;
                const float height = tall[static_cast<std::size_t>(i)];
                if (y + height < area.y - 6 || y > area.y + area.height + 6) continue;
                const bool big = i == nearest;
                const float centre = y + height / 2;
                float base = 0.8f;
                if (synced) {
                    const float distance = static_cast<float>(std::abs(i - nearest));
                    base = big ? 1.0f : std::max(0.15f, 0.45f - 0.15f * (distance - 1));
                }
                const float edge = clamp01((centre - area.y) / 30) * clamp01((area.y + area.height - centre) / 30);
                const float lineAlpha = alpha * base * edge;
                if (lineAlpha <= 0.01f) continue;
                const auto& rows = (*state.lyricRows)[static_cast<std::size_t>(i)];
                TextStyle style = lockLyricStyle(big);
                style.maxLines = std::max(1, big ? rows.large : rows.small);
            // Its share of the height, as that glides between the two sizes.
            const float near = synced ? clamp01(1 - std::abs(position - static_cast<float>(i))) : 0.0f;
            const float romanTall = lerp(romanRoom(rows.romanSmall, romanSmallRow),
                                         romanRoom(rows.romanLarge, romanBigRow), near);
            if (romanTall > 0) {
                TextStyle under = lyricRomanStyle(big);
                under.maxLines = big ? rows.romanLarge : rows.romanSmall;
                if (big && i == state.lyrics.index && state.lyrics.current.wordLit) {
                    under.litBytes = state.lyrics.current.romanLitBytes;
                    under.litColor = accent;
                }
                b.label({area.x, y + height - pad / 2 - romanTall + romanGap, area.width, romanTall - romanGap}, lines.roman[static_cast<std::size_t>(i)], under, lineAlpha, true);
            }
                std::string content = lines.text[static_cast<std::size_t>(i)];
                if (big) {
                    style.color = state.lyrics.current.wordLit ? theme::onSurfaceVariant : accent;
                    if (i == state.lyrics.index && state.lyrics.current.wordLit &&
                        state.lyrics.current.text == content) {
                        style.litBytes = state.lyrics.current.litBytes;
                        style.litColor = accent;
                    }
                }
                b.label({area.x, y + pad / 2, area.width, height - pad - romanTall}, std::move(content), style, lineAlpha, true);
            }
        }
        b.layer = nullptr;
        next = card.y + playerHeight + gap;
    }

    // The notifications that came while locked.
    {
        const Rect card{std::round(columnX), std::round(next), columnWidth, notesHeight};
        b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, 0.88f * alpha));
        b.scene.pills.push_back(card);
        b.label({card.x + 20, card.y + 18, columnWidth - 40, 20},
                state.notes.empty() ? std::string("Notifications")
                                    : "Notifications  ·  " + std::to_string(state.notes.size()),
                text(theme::weightBold, theme::onSurface, theme::textLg), alpha, true);
        float y = card.y + 18 + 20 + 18;
        if (state.notes.empty()) {
            b.label({card.x, y + 25 - 16, card.width, 32}, utf8(0xF009A), iconSized(theme::primary, 28), alpha);
            b.label({card.x, y + 55 - 8, card.width, 16}, "You are all caught up",
                    text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha);
        }
        const float contentWidth = columnWidth - 40;
        for (const Row& row : rows) {
            const LockNote& note = *row.note;
            if (row.picture) {
                const Rect icon{card.x + 20, y, 44, 44};
                b.scene.pictures.push_back({icon, theme::shapeMd, note.icon, alpha});
            }
            const float textX = card.x + 20 + (row.picture ? 44 + 12 : 0);
            const float textWidth = contentWidth - (row.picture ? 44 + 12 : 0);
            const TextStyle small = text(theme::weightText, theme::onSurfaceVariant, theme::textSm);
            const float ageWidth = measure(note.ago, small);
            b.label({textX, y, textWidth - ageWidth - 6, 15}, note.app, small, alpha, true);
            b.label({textX + textWidth - ageWidth - 1, y, ageWidth + 2, 15}, note.ago, small, alpha, true);
            b.label({textX, y + 16, textWidth, 19}, note.summary, text(theme::weightBold, theme::onSurface, 15), alpha, true);
            if (!note.body.empty())
                b.label({textX, y + 16 + 19 + 1, textWidth, 16}, note.body,
                        text(theme::weightText, theme::onSurfaceVariant, theme::textMd), alpha, true);
            y += row.height + 18;
        }
        if (hidden > 0)
            b.label({card.x + 20, y, contentWidth, 16}, "+" + std::to_string(hidden) + " more",
                    text(theme::weightText, theme::primary, theme::textMd), alpha, true);
    }

    // The session buttons, bottom left. The first click on one arms it: it widens into
    // "Log out?" and the next click does it.
    {
        struct Button {
            const char* id;
            char32_t glyph;
            const char* label;
        };
        const Button list[] = {{"logout", 0xF0343, "Log out?"}, {"reboot", 0xF0709, "Restart?"},
                               {"poweroff", 0xF0425, "Power off?"}};
        const TextStyle confirm = text(theme::weightBold, theme::onErrorContainer, theme::textLg);
        std::array<float, 3> widths{};
        float row = 0;
        for (int i = 0; i < 3; ++i) {
            const float armed = std::clamp(state.armed[static_cast<std::size_t>(i)], 0.0f, 1.2f);
            widths[static_cast<std::size_t>(i)] = 52 + armed * (8 + measure(list[i].label, confirm) + 16);
            row += widths[static_cast<std::size_t>(i)] + (i < 2 ? 8 : 0);
        }
        const Rect bar{margin, height - 40 - 68 + lift, row + 16, 68};
        b.shapeOnScreen(bar, 34, faded(theme::surfaceContainerHigh, 0.82f * alpha));
        b.scene.pills.push_back(bar);
        float x = bar.x + 8;
        for (int i = 0; i < 3; ++i) {
            const float armed = clamp01(state.armed[static_cast<std::size_t>(i)]);
            const Rect rect{x, bar.y + 8, widths[static_cast<std::size_t>(i)], 52};
            const Control control{ControlKind::PowerAction, list[i].id};
            const theme::Color fill = theme::mix(theme::surfaceContainerHighest, theme::errorContainer, armed);
            const theme::Color ink = theme::mix(theme::onSurface, theme::onErrorContainer, armed);
            b.buttonOnScreen(control, rect, b.pressedRadius(control, lerp(26.0f, 20.0f, armed), theme::shapeMd),
                             faded(fill, alpha), ink);
            b.label({rect.x, rect.y, 52, 52}, utf8(list[i].glyph), iconSized(ink, 22), alpha);
            if (armed > 0.05f)
                b.label({rect.x + 52 + 2, rect.y, rect.width - 52 - 2, 52}, list[i].label, confirm, alpha * armed, true);
            x += rect.width + 8;
        }
    }
    return std::move(b.scene);
}
