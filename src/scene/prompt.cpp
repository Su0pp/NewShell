// The password prompt.
#include "builder.hpp"

using namespace drawing;

TextStyle promptMessageStyle() {
    TextStyle style = text(theme::weightText, theme::onSurface, 14);
    style.maxLines = 5;
    style.centred = true;
    return style;
}

TextStyle promptCommandStyle() {
    TextStyle style = text(400, theme::onSurfaceVariant, theme::textSm);
    style.family = "monospace";
    style.maxLines = 3;
    return style;
}

Scene layoutPrompt(float width, float height, const PromptState& state, const Interaction& ui) {
    BarState dummy;
    Builder b{dummy, ui, height, {}};
    Scene& scene = b.scene;
    const float alpha = clamp01(state.present);
    b.shapeOnScreen({0, 0, width, height}, 0.0f, faded({0, 0, 0, 1}, 0.55f * alpha));

    const float messageHeight = 20.0f * static_cast<float>(std::clamp(state.messageLines, 1, 5));
    const float commandHeight =
        state.command.empty() ? 0 : 12 + 18.0f * static_cast<float>(std::clamp(state.commandLines, 1, 3)) + 12;
    const std::string note = state.checking ? "Checking\u2026" : !state.error.empty() ? state.error : state.info;
    const float cardHeight = 24 + 56 + 14 + 26 + 8 + messageHeight + (commandHeight > 0 ? 14 + commandHeight : 0) + 16 +
                             40 + 10 + 52 + 8 + 18 + 12 + 44 + 24;
    // It grows a little into place.
    const float lift = (1 - state.present) * 24;
    const Rect card{std::round((width - promptWidth) / 2 + state.shake), std::round((height - cardHeight) / 2 + lift),
                    promptWidth, cardHeight};
    b.shapeOnScreen({card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeXl + 1,
                    faded(theme::outlineVariant, alpha));
    b.shapeOnScreen(card, theme::shapeXl, faded(theme::surfaceContainerHigh, alpha));
    scene.popupPanels.push_back(card);
    scene.hits.push_back({card, {ControlKind::Panel}});
    const float left = card.x + 24;
    float y = card.y + 24;

    const Rect badge{card.x + (promptWidth - 56) / 2, y, 56, 56};
    b.shapeOnScreen(badge, 20, faded(theme::primaryContainer, alpha));
    if (state.icon) {
        scene.pictures.push_back({{badge.x + 10, badge.y + 10, 36, 36}, 6, state.icon, alpha});
    } else {
        b.label(badge, "\U000F099D", iconSized(theme::onPrimaryContainer, 28), alpha);
    }
    y += 56 + 14;
    b.label({left, y, promptTextWidth, 26}, "Password needed", text(theme::weightBold, theme::onSurface, 20), alpha);
    y += 26 + 8;
    b.label({left, y, promptTextWidth, messageHeight}, state.message, promptMessageStyle(), alpha);
    y += messageHeight;
    if (commandHeight > 0) {
        y += 14;
        b.shapeOnScreen({left, y, promptTextWidth, commandHeight}, theme::shapeMd, faded(theme::surfaceContainerLow, alpha));
        b.label({left + 12, y, promptTextWidth - 24, commandHeight}, state.command, promptCommandStyle(), alpha, true);
        y += commandHeight;
    }
    y += 16;

    // Who answers. With several to choose from it is a button.
    {
        const Control control{ControlKind::PromptUser};
        const Rect row{left, y, promptTextWidth, 40};
        if (state.canSwitch) {
            b.buttonOnScreen(control, row, b.pressedRadius(control, 20, theme::shapeSm),
                             faded(theme::surfaceContainerHighest, alpha), theme::onSurface);
        } else {
            b.shapeOnScreen(row, 20, faded(theme::surfaceContainer, alpha));
        }
        b.label({row.x + 8, row.y, 32, 40}, glyphAccount, iconSized(theme::primary, 20), alpha);
        b.label({row.x + 44, row.y, row.width - 130, 40}, state.user, text(theme::weightBold, theme::onSurface), alpha, true);
        if (state.canSwitch)
            b.label({row.x + row.width - 80, row.y, 68, 40}, "Change", text(theme::weightText, theme::primary, theme::textSm), alpha);
        y += 40 + 10;
    }

    const bool wrong = !state.error.empty() && !state.checking;
    const Rect field{left, y, promptTextWidth, 52};
    b.shapeOnScreen(field, 26, faded(wrong ? theme::error : theme::primary, alpha));
    b.shapeOnScreen({field.x + 2, field.y + 2, field.width - 4, field.height - 4}, 24, faded(theme::surfaceContainerHighest, alpha));
    b.label({field.x + 8, field.y, 36, field.height}, glyphLock, iconSized(theme::onSurfaceVariant, 18), alpha);
    const float textX = field.x + 46;
    const float right = state.canReveal ? 52.0f : 18.0f;
    if (state.typed == 0) {
        if (!state.checking && !state.stopped)
            b.shapeOnScreen({textX, field.y + 16, 2, 20}, 1, faded(theme::primary, alpha));
        b.label({textX + 6, field.y, field.width - 46 - right - 6, field.height}, state.prompt,
                text(theme::weightText, theme::onSurfaceVariant, theme::textLg), alpha, true);
    } else if (!state.text.empty()) {
        b.label({textX, field.y, field.width - 46 - right, field.height}, state.text,
                text(theme::weightText, theme::onSurface, theme::textLg), alpha, true);
    } else {
        const int most = static_cast<int>((field.width - 46 - right - (state.capsLock ? 44 : 0)) / 15);
        for (int i = 0; i < std::min(state.typed, most); ++i)
            b.shapeOnScreen({textX + 1 + static_cast<float>(i) * 15, field.y + 20.5f, 11, 11}, 5.5f, faded(theme::onSurface, alpha));
    }
    if (state.capsLock)
        b.label({field.x + field.width - right - 44, field.y, 40, field.height}, "CAPS",
                text(theme::weightBold, theme::tertiary, theme::textSm), alpha);
    if (state.canReveal) {
        const Control reveal{ControlKind::PromptReveal};
        const Rect eye{field.x + field.width - 46, field.y + 6, 40, 40};
        b.buttonOnScreen(reveal, eye, b.pressedRadius(reveal, 20, theme::shapeSm), {0, 0, 0, 0}, theme::onSurface);
        b.label(eye, state.revealed ? "\U000F0209" : "\U000F0208", iconSized(theme::onSurfaceVariant, 20), alpha);
    }
    y += 52 + 8;
    if (!note.empty())
        b.label({left + 8, y, promptTextWidth - 16, 18}, note,
                text(theme::weightText, wrong ? theme::error : theme::onSurfaceVariant, theme::textMd), alpha);
    else
        b.label({left + 8, y, promptTextWidth - 16, 18}, state.action, text(theme::weightText, theme::outline, theme::textSm), alpha);
    y += 18 + 12;

    const float half = (promptTextWidth - 10) / 2;
    const Control no{ControlKind::PromptCancel}, yes{ControlKind::PromptAccept};
    const Rect noRect{left, y, half, 44}, yesRect{left + half + 10, y, half, 44};
    b.buttonOnScreen(no, noRect, b.pressedRadius(no, 22, theme::shapeSm), faded(theme::surfaceContainerHighest, alpha), theme::onSurface);
    b.label(noRect, "Cancel", text(theme::weightBold, theme::onSurface, 14), alpha);
    const bool ready = state.stopped || (state.typed > 0 && !state.checking);
    b.buttonOnScreen(yes, yesRect, b.pressedRadius(yes, 22, theme::shapeSm),
                     faded(ready ? theme::primary : theme::surfaceContainerHighest, alpha), ready ? theme::onPrimary : theme::outline);
    b.label(yesRect, state.stopped ? "Try again" : "Continue",
            text(theme::weightBold, ready ? theme::onPrimary : theme::outline, 14), alpha);
    return std::move(b.scene);
}
