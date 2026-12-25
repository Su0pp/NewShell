#include "resting.hpp"

#include "app.hpp"

RestingMouse::RestingMouse(const App& app, std::string monitor, int width, int height)
    : app_(app), monitor_(std::move(monitor)), width_(width), height_(height) {}

std::optional<std::pair<float, float>> RestingMouse::ask() {
    const WindowManager* wm = app_.wm();
    if (!wm) return std::nullopt;
    const auto mouse = wm->cursor();
    if (!mouse) return std::nullopt;
    if (!std::exchange(looked_, true)) {
        for (const auto& screen : wm->screens()) {
            if (screen.name != monitor_) continue;
            origin_ = {static_cast<float>(screen.x) + (width_ > 0 ? static_cast<float>(screen.width - width_) / 2 : 0.0f),
                       static_cast<float>(screen.y) + (height_ > 0 ? static_cast<float>(screen.height - height_) / 2 : 0.0f)};
        }
    }
    if (!origin_) return std::nullopt;
    return std::pair{static_cast<float>(mouse->first) - origin_->first, static_cast<float>(mouse->second) - origin_->second};
}
