#include "menu.hpp"

#include <algorithm>

#include "app.hpp"

namespace {
constexpr float rowHeight = 38, inset = 6, divider = 9;
TextStyle entryStyle(bool danger) {
    return {theme::fontText, theme::textMd, theme::weightText, danger ? theme::error : theme::onSurface};
}
}  // namespace

ContextMenu::ContextMenu(App& app, wl_output* output, std::string outputName, float x, float y, bool fromBottom,
                         std::vector<MenuEntry> entries)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "newshell-menu"), outputName_(std::move(outputName)), resting_(app, outputName_), x_(x), y_(y),
      fromBottom_(fromBottom), entries_(std::move(entries)) {
    zwlr_layer_surface_v1_set_anchor(layer_, ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP | ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM |
                                                 ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(layer_, -1);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_EXCLUSIVE);
    present_.setTarget(1.0f);
    map();
}

void ContextMenu::close() {
    if (!open_) return;
    open_ = false;
    present_.setTarget(0.0f);
    zwlr_layer_surface_v1_set_keyboard_interactivity(layer_, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    setInput({});
    requestRedraw();
}

void ContextMenu::choose(int entry) {
    if (!open_ || entry < 0 || entry >= static_cast<int>(entries_.size())) return;
    const MenuEntry& chosen = entries_[static_cast<std::size_t>(entry)];
    if (chosen.act && chosen.atOnce) chosen.act();
    else if (chosen.act) app_.defer(chosen.act);
    close();
}

void ContextMenu::typed(const KeyPress& press) {
    const int count = static_cast<int>(entries_.size());
    switch (press.kind) {
        case KeyPress::Kind::Down:
        case KeyPress::Kind::Tab: selected_ = (selected_ + 1) % count; break;
        case KeyPress::Kind::Up: selected_ = selected_ <= 0 ? count - 1 : selected_ - 1; break;
        case KeyPress::Kind::Enter: choose(selected_); return;
        default: return;
    }
    requestRedraw();
}

bool ContextMenu::pointerMoved(float x, float y) {
    if (resting_.settling())
        if (const auto real = resting_.ask()) std::tie(x, y) = *real;
    return LayerWindow::pointerMoved(x, y);
}

void ContextMenu::pointerButton(bool pressed) {
    if (pressed) {
        if (const auto real = resting_.ask()) {
            LayerWindow::pointerMoved(real->first, real->second);
            moved_ = true;
        }
        ui_.press();
        // Outside: gone at the press, as menus are.
        if (ui_.hovered().kind == ControlKind::None) close();
    } else {
        const Control clicked = ui_.release();
        // Where a mouse that has not moved yet is, is not known while a compositor slides the menu in.
        if (clicked.kind == ControlKind::MenuItem && moved_) choose(std::atoi(clicked.id.c_str()));
    }
    requestRedraw();
}

bool ContextMenu::advance(float seconds) {
    present_.step(seconds);
    return !present_.resting();
}

Scene ContextMenu::layout(Renderer& renderer) {
    Scene scene;
    const float alpha = std::clamp(present_.value(), 0.0f, 1.0f);
    float width = 190, height = 2 * inset;
    for (const MenuEntry& entry : entries_) {
        width = std::max(width, renderer.textWidth(entry.label, entryStyle(false)) + 44 + 20 + 2 * inset);
        height += rowHeight + (entry.divided ? divider : 0);
    }
    width = std::min(width, 380.0f);
    const float w = static_cast<float>(width_), h = static_cast<float>(height_);
    float y = fromBottom_ ? h - y_ - height : y_;
    if (!fromBottom_ && y + height > h - 8) y = y_ - height;  // no room below: above the pointer
    card_ = {std::clamp(x_, 8.0f, std::max(8.0f, w - width - 8)), std::clamp(y, 8.0f, std::max(8.0f, h - height - 8)), width, height};
    const float lift = (1 - present_.value()) * (fromBottom_ ? 10 : -10);
    const Rect card{card_.x, card_.y + lift, card_.width, card_.height};
    const auto faded = [&](theme::Color color, float opacity) {
        color.a *= opacity * alpha;
        return color;
    };
    scene.shapes.push_back({{card.x - 1, card.y - 1, card.width + 2, card.height + 2}, theme::shapeLg + 1, faded(theme::outlineVariant, 1)});
    scene.shapes.push_back({card, theme::shapeLg, faded(theme::surfaceContainerHigh, 1)});
    scene.hits.push_back({card, {ControlKind::Panel}});
    float at = card.y + inset;
    for (std::size_t i = 0; i < entries_.size(); ++i) {
        const MenuEntry& entry = entries_[i];
        if (entry.divided) {
            scene.shapes.push_back({{card.x + inset + 8, at + divider / 2 - 0.5f, card.width - 2 * inset - 16, 1}, 0, faded(theme::outlineVariant, 0.7f)});
            at += divider;
        }
        const Rect row{card.x + inset, at, card.width - 2 * inset, rowHeight};
        const Control control{ControlKind::MenuItem, std::to_string(i)};
        const float layer = theme::hoverLayer * (static_cast<int>(i) == selected_ ? 1.5f : ui_.hoverAmount(control)) +
                            theme::pressLayer * ui_.pressAmount(control);
        if (layer > 0.004f) scene.shapes.push_back({row, theme::shapeMd, faded(entry.danger ? theme::error : theme::onSurface, layer)});
        scene.hits.push_back({row, control});
        scene.labels.push_back({{row.x + 8, row.y, 28, row.height}, entry.glyph,
                                {theme::fontIcon, 18, 400, entry.danger ? theme::error : theme::onSurfaceVariant, true}, alpha});
        scene.labels.push_back({{row.x + 44, row.y, row.width - 54, row.height}, entry.label, entryStyle(entry.danger), alpha, true});
        at += rowHeight;
    }
    return scene;
}
