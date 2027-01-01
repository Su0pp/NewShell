// Finding what lies under the pointer.
#include "builder.hpp"

using namespace drawing;

Control Scene::controlAt(float x, float y) const {
    for (const HitArea& hit : std::views::reverse(hits)) {
        const Rect& r = hit.rect;
        if (x >= r.x && x < r.x + r.width && y >= r.y && y < r.y + r.height) return hit.control;
    }
    return {};
}

std::optional<Rect> Scene::areaOf(const Control& control) const {
    for (const HitArea& hit : hits) {
        if (hit.control == control) return hit.rect;
    }
    return std::nullopt;
}

std::optional<AudioTarget> audioTarget(const Control& control) {
    switch (control.kind) {
        case ControlKind::Volume: return AudioTarget{AudioTarget::Kind::Output};
        case ControlKind::Level:
        case ControlKind::Mute:
        case ControlKind::LevelArea:
        case ControlKind::DeviceMenu: break;
        default: return std::nullopt;
    }
    if (control.id == "out") return AudioTarget{AudioTarget::Kind::Output};
    if (control.id == "in") return AudioTarget{AudioTarget::Kind::Input};
    std::uint32_t index = 0;
    const char* const end = control.id.data() + control.id.size();
    const auto [stopped, error] = std::from_chars(control.id.data(), end, index);
    if (error != std::errc{} || stopped != end) return std::nullopt;
    return AudioTarget{AudioTarget::Kind::App, index};
}
