// The capture overlay, and the frame around a page being scrolled.
#include "builder.hpp"

using namespace drawing;

namespace {

constexpr const char* glyphCamera = "\U000F0100";
constexpr const char* glyphSelection = "\U000F0489";
constexpr const char* glyphMonitor = "\U000F0379";
constexpr const char* glyphWindowMax = "\U000F08C6";
constexpr const char* glyphTimer = "\U000F13AB";
constexpr const char* glyphVolume = "\U000F057E";
constexpr const char* glyphMic = "\U000F036C";
constexpr const char* glyphPen = "\U000F03EB";
constexpr const char* glyphArrow = "\U000F005C";
constexpr const char* glyphBox = "\U000F0763";
constexpr const char* glyphMarker = "\U000F0E31";
constexpr const char* glyphBlur = "\U000F00B5";
constexpr const char* glyphPixelate = "\U000F013A";
constexpr const char* glyphRedo = "\U000F044E";
constexpr const char* glyphUndo = "\U000F054C";
constexpr const char* glyphDraw = "\U000F0F49";
constexpr const char* glyphOcr = "\U000F113D";
constexpr const char* glyphScroll = "\U000F084F";
constexpr const char* glyphRecord = "\U000F044A";
constexpr const char* glyphStop = "\U000F04DB";
constexpr const char* glyphCopy = "\U000F018F";
constexpr const char* glyphSave = "\U000F0193";
constexpr const char* glyphHistory = "\U000F02DA";
constexpr const char* glyphFolder = "\U000F024B";
constexpr const char* glyphTrash = "\U000F01B4";
constexpr const char* glyphOpen = "\U000F03CC";
constexpr const char* glyphMovie = "\U000F0381";

struct CaptureBar {
    Rect bar{};
    Rect kind{};
    Rect mode[3]{};
    Rect delay{}, copy{}, save{}, mark{}, ocr{}, scroll{}, go{}, recents{};
    float separators[3] = {0, 0, 0};  // x of the dividers
};

CaptureBar captureBarLayout(float width, float height, bool record) {
    constexpr float pad = 10, buttonHeight = 44, gap = 4;
    CaptureBar l;
    float x = pad;
    l.kind = {x, 0, 112, buttonHeight};
    x += 112 + gap + 6;
    l.separators[2] = x;
    x += 10;
    for (int i = 0; i < 3; ++i) {
        l.mode[i] = {x, 0, i == 1 ? 108.0f : 98.0f, buttonHeight};
        x += l.mode[i].width + gap;
    }
    x += 6;
    l.separators[0] = x;
    x += 10;
    l.delay = {x, 0, 108, buttonHeight};
    x += 108 + gap;
    const float second = record ? 92 : 82;
    l.copy = {x, 0, second, buttonHeight};
    x += second + gap;
    l.save = {x, 0, second, buttonHeight};
    x += second + gap;
    if (!record) {
        l.mark = {x, 0, 82, buttonHeight};
        x += 82 + gap;
        l.ocr = {x, 0, 80, buttonHeight};
        x += 80 + gap;
        l.scroll = {x, 0, 84, buttonHeight};
        x += 84 + gap;
    }
    x += 6;
    l.separators[1] = x;
    x += 10;
    l.go = {x, 0, 124, buttonHeight};
    x += 124 + gap;
    l.recents = {x, 0, buttonHeight, buttonHeight};
    x += buttonHeight + pad;
    const float barWidth = x;
    const float left = std::round((width - barWidth) / 2);
    const float top = height - 28 - captureBarHeight;
    l.bar = {left, top, barWidth, captureBarHeight};
    const auto place = [&](Rect& r) {
        r.x += left;
        r.y = top + (captureBarHeight - buttonHeight) / 2;
    };
    for (Rect& r : l.mode) place(r);
    for (Rect* r : {&l.kind, &l.delay, &l.copy, &l.save, &l.mark, &l.ocr, &l.scroll, &l.go, &l.recents}) place(*r);
    l.separators[0] += left;
    l.separators[1] += left;
    l.separators[2] += left;
    return l;
}

}  // namespace

Rect captureBarRect(float width, float height) { return captureBarLayout(width, height, false).bar; }

Scene layoutCapture(float width, float height, const CaptureState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const float alpha = clamp01(state.present);
    if (alpha <= 0.001f) return std::move(b.scene);
    const theme::Color black{0, 0, 0, 1};

    // ---- The dimming, and the frame around what will be captured ----
    const float dim = 0.5f * alpha;
    if (!state.hasSelection) {
        b.shapeOnScreen({0, 0, width, height}, 0.0f, faded(black, dim));
    } else {
        const Rect r = state.selection;
        b.shapeOnScreen({0, 0, width, std::max(0.0f, r.y)}, 0.0f, faded(black, dim));
        b.shapeOnScreen({0, r.y + r.height, width, std::max(0.0f, height - (r.y + r.height))}, 0.0f, faded(black, dim));
        b.shapeOnScreen({0, r.y, std::max(0.0f, r.x), r.height}, 0.0f, faded(black, dim));
        b.shapeOnScreen({r.x + r.width, r.y, std::max(0.0f, width - (r.x + r.width)), r.height}, 0.0f, faded(black, dim));
        constexpr float line = 2;
        const theme::Color edge = faded(theme::primary, alpha);
        b.shapeOnScreen({r.x - line, r.y - line, r.width + 2 * line, line}, 0.0f, edge);
        b.shapeOnScreen({r.x - line, r.y + r.height, r.width + 2 * line, line}, 0.0f, edge);
        b.shapeOnScreen({r.x - line, r.y, line, r.height}, 0.0f, edge);
        b.shapeOnScreen({r.x + r.width, r.y, line, r.height}, 0.0f, edge);
        if (state.handles) {
            const float xs[3] = {r.x, r.x + r.width / 2, r.x + r.width};
            const float ys[3] = {r.y, r.y + r.height / 2, r.y + r.height};
            for (int iy = 0; iy < 3; ++iy)
                for (int ix = 0; ix < 3; ++ix) {
                    if (ix == 1 && iy == 1) continue;
                    b.shapeOnScreen({xs[ix] - 6, ys[iy] - 6, 12, 12}, 6, faded(theme::onPrimary, alpha));
                    b.shapeOnScreen({xs[ix] - 4, ys[iy] - 4, 8, 8}, 4, edge);
                }
        }
        // How big it is, and which window.
        std::string size = std::format("{} × {}", static_cast<int>(std::lround(state.areaWidth)),
                                       static_cast<int>(std::lround(state.areaHeight)));
        if (!state.windowTitle.empty()) size = state.windowTitle + "   " + size;
        const float pillWidth = std::min(width - 16, titleWidthGuess(size, 7.6f) + 24);
        float py = r.y - 36;
        if (py < 8) py = r.y + 8;
        const float px = std::clamp(r.x, 8.0f, std::max(8.0f, width - pillWidth - 8));
        const Rect pill{px, py, pillWidth, 28};
        b.shapeOnScreen(pill, theme::shapeFull, faded(theme::surfaceContainer, 0.95f * alpha));
        b.label(pill, size, text(theme::weightBold, theme::onSurface, 12), alpha);
    }
    if (!state.note.empty()) {
        const float w = std::min(width - 32, titleWidthGuess(state.note, 8.4f) + 40);
        const Rect pill{(width - w) / 2, height / 2 - 20, w, 40};
        b.shapeOnScreen(pill, theme::shapeFull, faded(theme::surfaceContainer, 0.95f * alpha));
        b.label(pill, state.note, text(theme::weightBold, theme::onSurface, 15), alpha);
    }

    // ---- What was drawn on it ----
    {
        const auto dot = [&](float x, float y, float radius, theme::Color color) {
            b.shapeOnScreen({x - radius, y - radius, 2 * radius, 2 * radius}, radius, color);
        };
        const auto line = [&](std::pair<float, float> a, std::pair<float, float> z, float w, theme::Color color) {
            const float dx = z.first - a.first, dy = z.second - a.second;
            const float length = std::sqrt(dx * dx + dy * dy);
            const int steps = std::max(1, static_cast<int>(std::ceil(length / (w * 0.5f))));
            for (int i = 0; i <= steps; ++i) {
                const float t = static_cast<float>(i) / static_cast<float>(steps);
                dot(a.first + dx * t, a.second + dy * t, w / 2, color);
            }
        };
        for (const CaptureMark& mark : state.marks) {
            if (mark.points.empty() || captureMarkBrush(mark.tool)) continue;  // brushes change the picture itself
            const theme::Color color = faded(captureMarkColors[std::clamp(mark.color, 0, captureMarkColorCount - 1)], alpha);
            const float w = captureMarkWidth(mark.tool, mark.size);
            const auto first = mark.points.front();
            const auto last = mark.points.back();
            switch (mark.tool) {
                case CaptureMark::Pen:
                    if (mark.points.size() == 1) dot(first.first, first.second, w / 2, color);
                    for (std::size_t i = 1; i < mark.points.size(); ++i) line(mark.points[i - 1], mark.points[i], w, color);
                    break;
                case CaptureMark::Arrow: {
                    line(first, last, w, color);
                    const float dx = first.first - last.first, dy = first.second - last.second;
                    const float length = std::sqrt(dx * dx + dy * dy);
                    if (length < 1) break;
                    const float head = std::min(std::max(26.0f, w * 4), length * 0.5f);
                    const float angle = std::atan2(dy, dx);
                    for (const float turn : {0.5f, -0.5f})
                        line(last, {last.first + head * std::cos(angle + turn), last.second + head * std::sin(angle + turn)}, w, color);
                    break;
                }
                case CaptureMark::Box: {
                    const float x0 = std::min(first.first, last.first), x1 = std::max(first.first, last.first);
                    const float y0 = std::min(first.second, last.second), y1 = std::max(first.second, last.second);
                    const float t = w;
                    b.shapeOnScreen({x0 - t / 2, y0 - t / 2, x1 - x0 + t, t}, 0.0f, color);
                    b.shapeOnScreen({x0 - t / 2, y1 - t / 2, x1 - x0 + t, t}, 0.0f, color);
                    b.shapeOnScreen({x0 - t / 2, y0 - t / 2, t, y1 - y0 + t}, 0.0f, color);
                    b.shapeOnScreen({x1 - t / 2, y0 - t / 2, t, y1 - y0 + t}, 0.0f, color);
                    break;
                }
                case CaptureMark::Highlight: {
                    const float x0 = std::min(first.first, last.first), x1 = std::max(first.first, last.first);
                    const float y0 = std::min(first.second, last.second), y1 = std::max(first.second, last.second);
                    b.shapeOnScreen({x0, y0, x1 - x0, y1 - y0}, 0.0f, faded(captureMarkColors[std::clamp(mark.color, 0, captureMarkColorCount - 1)], 0.38f * alpha));
                    break;
                }
                default: break;
            }
        }
        // The brush under the pointer: as wide as the stroke it would make. The blur and pixelate
        // brushes leave no colour, so theirs is a light ring.
        if (state.brush && state.markUp && captureMarkSized(state.markTool)) {
            const float w = std::max(4.0f, captureMarkWidth(state.markTool, state.markSize));
            if (captureMarkBrush(state.markTool)) {
                const int steps = std::max(16, static_cast<int>(w * 1.6f));
                for (int i = 0; i < steps; ++i) {
                    const float angle = 6.2831853f * static_cast<float>(i) / static_cast<float>(steps);
                    dot(state.brushX + w / 2 * std::cos(angle), state.brushY + w / 2 * std::sin(angle), 1.25f,
                        faded(theme::Color{1, 1, 1, 1}, 0.85f * alpha));
                }
                b.shapeOnScreen({state.brushX - w / 2, state.brushY - w / 2, w, w}, w / 2, faded(theme::Color{1, 1, 1, 1}, 0.12f * alpha));
            } else {
                dot(state.brushX, state.brushY, w / 2, faded(captureMarkColors[std::clamp(state.markColor, 0, captureMarkColorCount - 1)], 0.55f * alpha));
            }
        }
    }

    // ---- The recent captures ----
    const CaptureBar bar = captureBarLayout(width, height, state.record);
    if (state.recentsOpen) {
        constexpr float cardW = 176, cardH = 132, gap = 10, pad = 12;
        const int shown = static_cast<int>(std::min<std::size_t>(state.recents.size(), 6));
        const float panelW = shown > 0 ? pad * 2 + shown * cardW + (shown - 1) * gap : 320;
        const Rect panel{std::round((width - panelW) / 2), bar.bar.y - 12 - (cardH + 2 * pad), panelW, cardH + 2 * pad};
        b.shapeOnScreen({panel.x - 1, panel.y - 1, panel.width + 2, panel.height + 2}, theme::shapeXl + 1,
                        faded(theme::outlineVariant, alpha));
        b.shapeOnScreen(panel, theme::shapeXl, faded(theme::surface, alpha));
        b.scene.hits.push_back({panel, {ControlKind::Panel}});
        if (shown == 0) {
            b.label(panel, "No captures yet", text(theme::weightText, theme::onSurfaceVariant, 15), alpha);
        }
        for (int i = 0; i < shown; ++i) {
            const CaptureRecent& item = state.recents[static_cast<std::size_t>(i)];
            const Rect card{panel.x + pad + i * (cardW + gap), panel.y + pad, cardW, cardH};
            const Control open{ControlKind::CaptureRecent, std::to_string(i)};
            b.buttonOnScreen(open, card, theme::shapeLg, faded(theme::surfaceContainerHigh, alpha), theme::onSurface);
            const Rect pic{card.x + 6, card.y + 6, card.width - 12, card.height - 12 - 22};
            if (item.thumbnail) {
                b.scene.pictures.push_back({pic, 10, item.thumbnail, alpha, true});
            } else {
                b.shapeOnScreen(pic, 10, faded(theme::surfaceContainerHighest, alpha));
                b.label(pic, item.video ? glyphMovie : glyphHistory, iconSized(theme::outline, 28), alpha);
            }
            b.label({card.x + 10, card.y + card.height - 26, card.width - 20, 20}, item.name,
                    text(theme::weightText, theme::onSurfaceVariant, 11), alpha, true);
            if (state.hoveredRecent == i) {
                // Open, copy, show in the folder, delete: small buttons over the corner of the picture.
                const char* glyphs[4] = {glyphOpen, glyphCopy, glyphFolder, glyphTrash};
                const ControlKind kinds[4] = {ControlKind::CaptureRecentOpen, ControlKind::CaptureRecentCopy,
                                              ControlKind::CaptureRecentFolder, ControlKind::CaptureRecentDelete};
                for (int k = 0; k < 4; ++k) {
                    const Rect cell{pic.x + pic.width - 4 - (4 - k) * 30, pic.y + 4, 28, 28};
                    const Control control{kinds[k], std::to_string(i)};
                    const bool danger = k == 3;
                    b.buttonOnScreen(control, cell, 14,
                                     faded(danger ? theme::errorContainer : theme::surfaceContainerHighest, 0.96f * alpha),
                                     danger ? theme::onErrorContainer : theme::onSurface);
                    b.label(cell, glyphs[k], iconSized(danger ? theme::onErrorContainer : theme::onSurface, 15), alpha);
                }
            }
        }
    }

    // ---- The drawing tools ----
    if (state.markUp && !state.record && !state.recentsOpen) {
        constexpr float pad = 8, button = 40, gap = 4, swatch = 30, sizeCell = 30;
        const float panelW = pad + captureMarkTools * (button + gap) + 13 + captureMarkSizes * (sizeCell + gap) + 13 +
                             captureMarkColorCount * (swatch + gap) + 13 + 2 * button + gap + pad;
        const Rect panel{std::round((width - panelW) / 2), bar.bar.y - 10 - (button + 2 * pad), panelW, button + 2 * pad};
        b.shapeOnScreen({panel.x - 1, panel.y - 1, panel.width + 2, panel.height + 2}, theme::shapeXl + 1,
                        faded(theme::outlineVariant, alpha));
        b.shapeOnScreen(panel, theme::shapeXl, faded(theme::surface, alpha));
        b.scene.hits.push_back({panel, {ControlKind::Panel}});
        float x = panel.x + pad;
        const float top = panel.y + pad;
        const auto separator = [&] {
            x += 4;
            b.shapeOnScreen({x, panel.y + 12, 1, panel.height - 24}, 0.0f, faded(theme::outlineVariant, alpha));
            x += 9;
        };
        const char* tools[captureMarkTools] = {glyphPen, glyphArrow, glyphBox, glyphMarker, glyphBlur, glyphPixelate};
        const char* toolIds[captureMarkTools] = {"pen", "arrow", "box", "highlight", "blur", "pixelate"};
        for (int i = 0; i < captureMarkTools; ++i) {
            const bool on = state.markTool == i;
            const Rect r{x, top, button, button};
            const theme::Color content = on ? theme::onPrimaryContainer : theme::onSurfaceVariant;
            b.buttonOnScreen({ControlKind::MarkTool, toolIds[i]}, r, 20,
                             faded(on ? theme::primaryContainer : theme::Color{0, 0, 0, 0}, alpha), content);
            b.label(r, tools[i], iconSized(content, 20), alpha);
            x += button + gap;
        }
        separator();
        // The widths: a dot for each, as big as the line it makes (the brushes' scaled down to fit).
        const bool sized = captureMarkSized(state.markTool);
        for (int i = 0; i < captureMarkSizes; ++i) {
            const bool on = sized && state.markSize == i;
            const Rect r{x, top + (button - sizeCell) / 2, sizeCell, sizeCell};
            const theme::Color content = !sized ? theme::outlineVariant : on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
            b.buttonOnScreen({ControlKind::MarkSize, std::to_string(i)}, r, sizeCell / 2,
                             faded(on ? theme::secondaryContainer : theme::Color{0, 0, 0, 0}, alpha), content);
            const float d = 4.0f + 4.0f * static_cast<float>(i);
            b.shapeOnScreen({r.x + (sizeCell - d) / 2, r.y + (sizeCell - d) / 2, d, d}, d / 2, faded(content, alpha));
            x += sizeCell + gap;
        }
        separator();
        // The brushes take no colour.
        const float swatchAlpha = captureMarkBrush(state.markTool) ? 0.35f : 1.0f;
        for (int i = 0; i < captureMarkColorCount; ++i) {
            const bool on = state.markColor == i;
            const Rect r{x, top + (button - swatch) / 2, swatch, swatch};
            b.buttonOnScreen({ControlKind::MarkColor, std::to_string(i)}, r, swatch / 2,
                             faded(on ? theme::onSurface : theme::Color{0, 0, 0, 0}, swatchAlpha * alpha), theme::onSurface);
            // A dark colour gets a thin light edge, or it disappears into the panel.
            const theme::Color c = captureMarkColors[i];
            if (c.r + c.g + c.b < 0.3f)
                b.shapeOnScreen({r.x + 3, r.y + 3, swatch - 6, swatch - 6}, (swatch - 6) / 2, faded(theme::outline, swatchAlpha * alpha));
            b.shapeOnScreen({r.x + 4, r.y + 4, swatch - 8, swatch - 8}, (swatch - 8) / 2, faded(c, swatchAlpha * alpha));
            x += swatch + gap;
        }
        separator();
        const Rect undo{x, top, button, button};
        const bool can = !state.marks.empty();
        const theme::Color undoContent = can ? theme::onSurface : theme::outline;
        b.buttonOnScreen({ControlKind::MarkUndo}, undo, 20, faded(theme::Color{0, 0, 0, 0}, alpha), undoContent);
        b.label(undo, glyphUndo, iconSized(undoContent, 20), alpha);
        const Rect redo{x + button + gap, top, button, button};
        const theme::Color redoContent = state.canRedo ? theme::onSurface : theme::outline;
        b.buttonOnScreen({ControlKind::MarkRedo}, redo, 20, faded(theme::Color{0, 0, 0, 0}, alpha), redoContent);
        b.label(redo, glyphRedo, iconSized(redoContent, 20), alpha);
    }

    // ---- The bar ----
    b.shapeOnScreen({bar.bar.x - 1, bar.bar.y - 1, bar.bar.width + 2, bar.bar.height + 2}, theme::shapeXl + 1,
                    faded(theme::outlineVariant, alpha));
    b.shapeOnScreen(bar.bar, theme::shapeXl, faded(theme::surface, alpha));
    b.scene.pills.push_back(bar.bar);
    b.scene.hits.push_back({bar.bar, {ControlKind::Panel}});
    const char* ids[3] = {"region", "window", "screen"};
    const char* names[3] = {"Region", "Window", "Screen"};
    const char* glyphs[3] = {glyphSelection, glyphWindowMax, glyphMonitor};
    for (int i = 0; i < 3; ++i) {
        const bool on = state.mode == ids[i];
        const Control control{ControlKind::CaptureMode, ids[i]};
        const theme::Color fill = on ? theme::primaryContainer : theme::Color{0, 0, 0, 0};
        const theme::Color content = on ? theme::onPrimaryContainer : theme::onSurfaceVariant;
        b.buttonOnScreen(control, bar.mode[i], 22, faded(fill, alpha), content);
        const Rect& r = bar.mode[i];
        b.label({r.x + 10, r.y, 28, r.height}, glyphs[i], iconSized(content, 20), alpha);
        b.label({r.x + 40, r.y, r.width - 48, r.height}, names[i], text(theme::weightBold, content, 14), alpha, true);
    }
    for (float x : bar.separators)
        b.shapeOnScreen({x, bar.bar.y + 14, 1, bar.bar.height - 28}, 0.0f, faded(theme::outlineVariant, alpha));
    const auto chip = [&](const Rect& r, ControlKind kind, const char* glyph, const std::string& label, bool on) {
        const Control control{kind};
        const theme::Color fill = on ? theme::secondaryContainer : theme::Color{0, 0, 0, 0};
        const theme::Color content = on ? theme::onSecondaryContainer : theme::onSurfaceVariant;
        b.buttonOnScreen(control, r, 22, faded(fill, alpha), content);
        b.label({r.x + 10, r.y, 26, r.height}, glyph, iconSized(content, 18), alpha);
        b.label({r.x + 38, r.y, r.width - 44, r.height}, label, text(theme::weightBold, content, 13), alpha, true);
    };
    chip(bar.delay, ControlKind::CaptureDelay, glyphTimer, state.delay > 0 ? std::format("{} s", state.delay) : "No delay",
         state.delay > 0);
    if (state.record) {
        chip(bar.copy, ControlKind::CaptureAudioDesktop, glyphVolume, "Sound", state.audioDesktop);
        chip(bar.save, ControlKind::CaptureAudioMic, glyphMic, "Mic", state.audioMic);
    } else {
        chip(bar.copy, ControlKind::CaptureCopy, glyphCopy, "Copy", state.copy);
        chip(bar.save, ControlKind::CaptureSave, glyphSave, "Save", state.save);
    }
    if (!state.record) {
        chip(bar.mark, ControlKind::CaptureMark, glyphDraw, "Mark", state.markUp);
        chip(bar.ocr, ControlKind::CaptureOcr, glyphOcr, "Text", false);
        chip(bar.scroll, ControlKind::CaptureScroll, glyphScroll, "Scroll", false);
    }
    {
        // Shot or Record: one button that shows what it is now and flips on a click.
        const Control kindControl{ControlKind::CaptureKind};
        b.buttonOnScreen(kindControl, bar.kind, 22, faded(theme::tertiaryContainer, alpha), theme::onTertiaryContainer);
        b.label({bar.kind.x + 10, bar.kind.y, 28, bar.kind.height}, state.record ? glyphMovie : glyphCamera,
                iconSized(theme::onTertiaryContainer, 20), alpha);
        b.label({bar.kind.x + 40, bar.kind.y, bar.kind.width - 48, bar.kind.height}, state.record ? "Record" : "Shot",
                text(theme::weightBold, theme::onTertiaryContainer, 14), alpha, true);
    }
    const Control go{ControlKind::CaptureGo};
    const theme::Color goFill = state.record ? theme::error : theme::primary;
    const theme::Color goContent = state.record ? theme::onError : theme::onPrimary;
    b.buttonOnScreen(go, bar.go, 22, faded(goFill, alpha), goContent);
    b.label({bar.go.x + 12, bar.go.y, 28, bar.go.height}, !state.record ? glyphCamera : state.recording ? glyphStop : glyphRecord,
            iconSized(goContent, 20), alpha);
    b.label({bar.go.x + 44, bar.go.y, bar.go.width - 52, bar.go.height}, 
            !state.record ? "Capture" : state.recording ? "Stop" : "Start",
            text(theme::weightBold, goContent, 14), alpha, true);
    const Control recents{ControlKind::CaptureRecents};
    b.buttonOnScreen(recents, bar.recents, 22,
                     faded(state.recentsOpen ? theme::secondaryContainer : theme::Color{0, 0, 0, 0}, alpha),
                     state.recentsOpen ? theme::onSecondaryContainer : theme::onSurfaceVariant);
    b.label(bar.recents, glyphHistory,
            iconSized(state.recentsOpen ? theme::onSecondaryContainer : theme::onSurfaceVariant, 20), alpha);
    return std::move(b.scene);
}

Scene layoutScroll(float width, float height, const ScrollState& state, const Interaction& ui) {
    BarState dummy;
    dummy.atBottom = false;
    Builder b{dummy, ui, height, {}};
    const Rect& r = state.area;
    // The dimming and the frame keep a pixel away from the area, or they would be in its picture.
    constexpr float away = 1, line = 2;
    const float x0 = r.x - away, y0 = r.y - away, x1 = r.x + r.width + away, y1 = r.y + r.height + away;
    const auto shape = [&](const Rect& rect, theme::Color color) {
        if (rect.width > 0 && rect.height > 0) b.shapeOnScreen(rect, 0.0f, color);
    };
    const theme::Color dim{0, 0, 0, 0.5f};
    shape({0, 0, width, y0}, dim);
    shape({0, y1, width, height - y1}, dim);
    shape({0, y0, x0, y1 - y0}, dim);
    shape({x1, y0, width - x1, y1 - y0}, dim);
    const theme::Color edge = state.bad ? theme::error : theme::primary;
    shape({x0 - line, y0 - line, x1 - x0 + 2 * line, line}, edge);
    shape({x0 - line, y1, x1 - x0 + 2 * line, line}, edge);
    shape({x0 - line, y0, line, y1 - y0}, edge);
    shape({x1, y0, line, y1 - y0}, edge);
    if (state.hidden) return std::move(b.scene);

    const Rect& bar = state.bar;
    b.shapeOnScreen({bar.x - 1, bar.y - 1, bar.width + 2, bar.height + 2}, bar.height / 2 + 1, theme::outlineVariant);
    b.shapeOnScreen(bar, bar.height / 2, theme::surface);
    b.scene.hits.push_back({bar, {ControlKind::Panel}});
    float end = bar.x + bar.width - 8;
    const float top = bar.y + 8, tall = bar.height - 16;
    const Rect leave{end - tall, top, tall, tall};
    b.buttonOnScreen({ControlKind::ScrollCancel}, leave, tall / 2, theme::surfaceContainerHighest, theme::onSurface);
    b.label(leave, "\U000F0156", iconSized(theme::onSurface, 18));
    end = leave.x - 6;
    const Rect done{end - 88, top, 88, tall};
    b.buttonOnScreen({ControlKind::ScrollDone}, done, tall / 2, theme::primary, theme::onPrimary);
    b.label(done, "Done", text(theme::weightBold, theme::onPrimary, 14));
    end = done.x - 6;
    if (state.canAuto) {
        const Rect self{end - 88, top, 88, tall};
        const theme::Color fill = state.running ? theme::secondaryContainer : theme::surfaceContainerHighest;
        const theme::Color content = state.running ? theme::onSecondaryContainer : theme::onSurface;
        b.buttonOnScreen({ControlKind::ScrollAuto}, self, tall / 2, fill, content);
        b.label({self.x + 10, self.y, 24, self.height}, state.running ? "\U000F03E4" : "\U000F040A", iconSized(content, 18));
        b.label({self.x + 38, self.y, self.width - 44, self.height}, state.running ? "Stop" : "Auto", text(theme::weightBold, content, 14), 1.0f, true);
        end = self.x - 6;
    }
    const theme::Color ink = state.bad ? theme::error : theme::primary;
    b.label({bar.x + 14, bar.y, 28, bar.height}, glyphScroll, iconSized(ink, 22));
    const float left = bar.x + 52;
    b.label({left, bar.y + 9, end - left - 4, 20}, state.words, text(theme::weightBold, state.bad ? theme::error : theme::onSurface, 13), 1.0f, true);
    b.label({left, bar.y + 28, end - left - 4, 18}, std::format("{} \u00d7 {}", state.pictureWidth, state.pictureHeight),
            text(theme::weightText, theme::onSurfaceVariant, theme::textSm), 1.0f, true);
    return std::move(b.scene);
}
