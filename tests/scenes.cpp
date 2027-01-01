// Draws every surface in many states and checks what must hold for each, whatever it looks like.
//
// `scene-tests --dump <file>` writes down all that was drawn instead. Two such files are the same when nothing was changed
// for the eye, which is what moving drawing code around should give.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <format>

#include "check.hpp"
#include "states.hpp"

namespace {

std::string words(const Rect& r) { return std::format("{} {} {} {}", r.x, r.y, r.width, r.height); }
std::string words(const Radii& r) { return std::format("{} {} {} {}", r.topLeft, r.topRight, r.bottomRight, r.bottomLeft); }
std::string words(const theme::Color& c) { return std::format("{} {} {} {}", c.r, c.g, c.b, c.a); }

void dump(std::ostream& out, const auto& l) {
    for (const Shape& s : l.shapes) out << "shape " << words(s.rect) << " / " << words(s.radii) << " / " << words(s.color) << '\n';
    for (const Wave& w : l.waves) out << std::format("wave {} {} {} {} {} {} {} / ", w.x, w.y, w.width, w.amplitude, w.wavelength, w.phase, w.thickness) << words(w.color) << '\n';
    for (const Picture& p : l.pictures) out << "picture " << words(p.rect) << std::format(" / {} {} {} {}\n", p.radius, p.image ? p.image->id : 0, p.opacity, p.fill);
    for (const Label& t : l.labels)
        out << "label " << words(t.box) << std::format(" / {} {} {} {} {} {} {} {} {} / ", t.style.family, t.style.size, t.style.weight, t.style.icon, t.style.maxLines, t.style.litBytes, t.style.top, t.style.centred, t.opacity)
            << words(t.style.color) << " / " << words(t.style.litColor) << ' ' << t.alignLeft << ' ' << t.text << '\n';
}

void dump(std::ostream& out, const View& view) {
    const Scene s = view.layout();
    out << "== " << view.name << '\n';
    dump(out, s);
    for (const Layer* layer : {&s.status, &s.deviceList, &s.top, &s.list, &s.over}) {
        out << "layer\n";
        dump(out, *layer);
    }
    out << "backdrop " << (s.backdrop ? s.backdrop->id : 0) << ' ' << words(s.backdropRect) << std::format(" {} {} {} ", s.backdropRadius, s.backdropOpacity, s.backdropAt) << words(s.backdropShade) << '\n';
    out << "clip " << words(s.listClip) << "\nworkspaces " << words(s.workspacePill) << '\n';
    for (const Rect& r : s.pills) out << "pill " << words(r) << '\n';
    for (const Rect& r : s.popupPanels) out << "panel " << words(r) << '\n';
    for (const Rect& r : s.meters) out << "meter " << words(r) << '\n';
    for (const HitArea& h : s.hits) out << "hit " << words(h.rect) << std::format(" / {} {}\n", static_cast<int>(h.control.kind), h.control.id);
    out << std::format("hidden {} {} {} {} {} {} {} lyrics {} {}\n", s.hiddenApps, s.hiddenDevices, s.hiddenEntries, s.hiddenEvents, s.hiddenDevicesBt, s.hiddenNetworks, s.hiddenNotes, s.lyricLeast, s.lyricMost);
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<View> views = allViews();
    if (argc == 3 && std::strcmp(argv[1], "--dump") == 0) {
        std::ofstream out(argv[2]);
        for (const View& view : views) dump(out, view);
        return out ? 0 : 1;
    }
    for (const View& view : views) {
        const Scene s = view.layout();
        const auto sane = [&](const auto& layer) {
            for (const Shape& one : layer.shapes) {
                const Rect& r = one.rect;
                CHECK_THAT(std::isfinite(r.x) && std::isfinite(r.y) && std::isfinite(r.width) && std::isfinite(r.height), view.name);
                CHECK_THAT(r.width >= 0 && r.height >= 0, view.name + ": a shape of a size below zero, " + words(r));
            }
            for (const Label& one : layer.labels) {
                CHECK_THAT(one.box.width >= 0 && one.box.height >= 0, view.name + ": no room for \"" + one.text + "\", " + words(one.box));
                CHECK_THAT(one.opacity >= 0 && one.opacity <= 1.01f, view.name + ": the opacity of \"" + one.text + "\"");
            }
        };
        sane(s);
        for (const Layer* layer : {&s.status, &s.deviceList, &s.top, &s.list, &s.over}) sane(*layer);
        CHECK_THAT(!s.hits.empty() || !view.settled || view.name.starts_with("picker") || view.name.starts_with("osd") || view.name.starts_with("scroll/3"), view.name + ": nothing to click");
        // (A crowded narrow bar has no room for its middle.) The lyric being sung is as bright as it gets, also when it is the first or the last and lies near the edge.
        const auto lyric = [&](int line) {
            const auto found = std::ranges::find(s.labels, std::format("Line number {} of the song", line), &Label::text);
            return found == s.labels.end() ? -1.0f : found->opacity;
        };
        for (const auto& [name, line] : {std::pair{"media, first", 0}, {"media, second", 1}, {"media, last", 23}})
            if (view.width > 2000 && view.name.find(name) != std::string::npos) CHECK_THAT(lyric(line) > 0.99f, view.name + std::format(": the sung line has an opacity of {}", lyric(line)));
        if (view.width > 2000 && view.name.find("media, second") != std::string::npos) CHECK_THAT(std::abs(lyric(0) - lyric(2)) < 0.01f, view.name + std::format(": the lines around it have {} and {}", lyric(0), lyric(2)));
        if (!view.settled) continue;
        for (const HitArea& hit : s.hits) {
            const Rect& r = hit.rect;
            const bool listed = s.listClip.width > 0;  // rows that are scrolled out of view are cut off
            CHECK_THAT(r.x >= -1 && r.x + r.width <= view.width + 1, view.name + std::format(": control {} {} beside the surface, ", static_cast<int>(hit.control.kind), hit.control.id) + words(r));
            CHECK_THAT(listed || (r.y >= -1 && r.y + r.height <= view.height + 1), view.name + std::format(": control {} {} above or below the surface, ", static_cast<int>(hit.control.kind), hit.control.id) + words(r));
        }
    }
    return finish("scenes");
}
