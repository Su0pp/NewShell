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
#include <map>

#include "check.hpp"
#include "pixels.hpp"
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

void dump(std::ostream& out, const std::string& name, const Scene& s) {
    out << "== " << name << '\n';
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

// Something on a button must not step to another pixel on its own while both slide along: that is seen as a shake.
int shakes(const Film& film, float scale, std::string& example) {
    struct Seat {
        float off, size;              // in the layout: from the shape's edge, and the shape's size
        float pixelsOff, pixelsSize;  // and on the screen
    };
    using Key = std::tuple<std::string, int, bool>;  // which of those with these words, and up and down or across
    std::map<Key, Seat> before;
    int count = 0;
    for (const Scene& scene : film.frames) {
        std::map<Key, Seat> now;
        std::map<std::string, int> seen;
        const auto look = [&](const auto& layer) {
            for (const Label& label : layer.labels) {
                // The shape it lies on: the smallest one around it.
                const float midX = label.box.x + label.box.width / 2, midY = label.box.y + label.box.height / 2;
                const Shape* under = nullptr;
                for (const Shape& s : layer.shapes)
                    if (midX > s.rect.x && midX < s.rect.x + s.rect.width && midY > s.rect.y && midY < s.rect.y + s.rect.height &&
                        (!under || s.rect.width * s.rect.height < under->rect.width * under->rect.height)) under = &s;
                if (!under) continue;
                const Rect real = pixels::snapped(under->rect, scale, scale);
                const float anchor = 9.3f * scale;  // half a glyph, more or less
                const int which = seen[label.text]++;
                const float glyph = label.alignLeft ? pixels::leading(label.box.x, scale, 0.3f) : pixels::centred(label.box.x, label.box.width, scale, anchor);
                now[{label.text, which, false}] = {midX - under->rect.x, under->rect.width, glyph - real.x, real.width};
                now[{label.text, which, true}] = {midY - under->rect.y, under->rect.height, pixels::centred(label.box.y, label.box.height, scale, anchor) - real.y, real.height};
            }
        };
        look(scene);
        for (const Layer* layer : {&scene.status, &scene.deviceList, &scene.top, &scene.list, &scene.over}) look(*layer);
        for (const auto& [key, seat] : now) {
            const auto old = before.find(key);
            if (old == before.end() || std::abs(old->second.off - seat.off) > 0.001f || std::abs(old->second.size - seat.size) > 0.001f) continue;
            if (old->second.pixelsOff == seat.pixelsOff && old->second.pixelsSize == seat.pixelsSize) continue;
            ++count;
            if (example.empty()) example = std::format("\"{}\" went from {} to {} on a shape of {} then {}{}", std::get<0>(key), old->second.pixelsOff, seat.pixelsOff, old->second.pixelsSize, seat.pixelsSize, std::get<2>(key) ? ", up and down" : "");
        }
        before = std::move(now);
    }
    return count;
}

}  // namespace

int main(int argc, char** argv) {
    const std::vector<View> views = allViews();
    if (argc == 3 && std::strcmp(argv[1], "--dump") == 0) {
        std::ofstream out(argv[2]);
        for (const View& view : views) dump(out, view.name, view.layout());
        for (const Film& film : allFilms(1))
            for (std::size_t i = 0; i < film.frames.size(); ++i) dump(out, std::format("film/{}/{}", film.name, i), film.frames[i]);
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
    for (const float scale : {1.0f, 1.25f, 1.5f, 2.0f})
        for (const Film& film : allFilms(scale)) {
            std::string example;
            const int count = shakes(film, scale, example);
            CHECK_THAT(count == 0, std::format("{}: {} shakes while opening, first {}", film.name, count, example));
        }
    return finish("scenes");
}
