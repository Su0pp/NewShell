#include "picker.hpp"

#include <algorithm>
#include <cmath>

#include "app.hpp"
#include "settings.hpp"

void Picker::show(std::shared_ptr<const Image> frozen) {
    frozen_ = std::move(frozen);
    if (app_.input()) app_.input()->updateCursor();
    requestRedraw();
}

Picker::Picker(App& app, wl_output* output, std::string outputName)
    : LayerWindow(app, output, ZWLR_LAYER_SHELL_V1_LAYER_OVERLAY, "capture"), outputName_(std::move(outputName)) {
    place(everyEdge);
    takeKeyboard(true);
    map();
}

void Picker::closed() { app_.closePicker(); }

int Picker::column() const {
    const int width = frozen_->size;
    return std::clamp(static_cast<int>(std::floor(pointer_->x * static_cast<float>(width) / static_cast<float>(width_))), 0, width - 1);
}

int Picker::row() const {
    const int height = frozen_->height ? frozen_->height : frozen_->size;
    return std::clamp(static_cast<int>(std::floor(pointer_->y * static_cast<float>(height) / static_cast<float>(height_))), 0, height - 1);
}

Colour Picker::at(int x, int y) const {
    const int width = frozen_->size, height = frozen_->height ? frozen_->height : frozen_->size;
    if (x < 0 || y < 0 || x >= width || y >= height) return {};
    const unsigned char* p = &frozen_->pixels[(static_cast<std::size_t>(y) * static_cast<std::size_t>(width) + static_cast<std::size_t>(x)) * 4];
    return {p[0], p[1], p[2]};
}

void Picker::take() {
    if (!pointer_ || !frozen_ || width_ <= 0) return;
    app_.pickedColour(at(column(), row()));
}

void Picker::typed(const KeyPress& press) {
    if (press.kind == KeyPress::Kind::Enter) {
        take();
        return;
    }
    if (width_ <= 0 || !frozen_) return;
    if (!pointer_) pointer_ = {static_cast<float>(width_) / 2, static_cast<float>(height_) / 2};
    // One pixel of the picture, which on a scaled monitor is less than one of the surface's.
    const float step = static_cast<float>(width_) / static_cast<float>(frozen_->size) * (press.shift ? 10.0f : 1.0f);
    float x = pointer_->x, y = pointer_->y;
    switch (press.kind) {
        case KeyPress::Kind::Left: x -= step; break;
        case KeyPress::Kind::Right: x += step; break;
        case KeyPress::Kind::Up: y -= step; break;
        case KeyPress::Kind::Down: y += step; break;
        default: return;
    }
    pointer_ = {std::clamp(x, 0.0f, static_cast<float>(width_) - 0.01f), std::clamp(y, 0.0f, static_cast<float>(height_) - 0.01f)};
    requestRedraw();
}

bool Picker::pointerMoved(float x, float y) {
    pointer_ = {x, y};
    requestRedraw();
    return false;
}

void Picker::pointerLeft() {
    pointer_.reset();
    requestRedraw();
}

void Picker::pointerButton(bool pressed) {
    if (pressed) take();
}

void Picker::pointerSecondary() { app_.closePicker(); }

void Picker::pointerScrolled(int steps) {
    across_ = std::clamp(across_ + 2 * steps, 5, 21);
    requestRedraw();
}

Scene Picker::layout(Renderer&) {
    PickerState state;
    if (pointer_ && frozen_) {
        state.shown = true;
        state.x = pointer_->x;
        state.y = pointer_->y;
        state.across = across_;
        const int cx = column(), cy = row(), half = across_ / 2;
        const Colour middle = at(cx, cy);
        for (int y = -half; y <= half; ++y)
            for (int x = -half; x <= half; ++x) {
                const Colour c = at(cx + x, cy + y);
                state.pixels.push_back({static_cast<float>(c.r) / 255.0f, static_cast<float>(c.g) / 255.0f, static_cast<float>(c.b) / 255.0f, 1});
            }
        state.code = middle.written(Settings::get().colorFormat());
    }
    return layoutPicker(static_cast<float>(width_), static_cast<float>(height_), state, ui_);
}

void Picker::underlay(Renderer& renderer) {
    if (frozen_) renderer.picture(whole(), 0.0f, *frozen_, 1.0f, false);
}

