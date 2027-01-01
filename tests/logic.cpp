// The parts that work things out without a screen.
#include <cmath>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <random>
#include <thread>

#include <poll.h>
#include <unistd.h>

#include "backup.hpp"
#include "calc.hpp"
#include "calendar.hpp"
#include "check.hpp"
#include "desktop.hpp"
#include "emoji.hpp"
#include "files.hpp"
#include "ical.hpp"
#include "loop.hpp"
#include "scene/layout.hpp"
#include "lyrics.hpp"
#include "palette.hpp"
#include "programname.hpp"
#include "scene.hpp"
#include "settings.hpp"
#include "steamicons.hpp"
#include "stitch.hpp"
#include "sun.hpp"
#include "when.hpp"
#include "words.hpp"

namespace fs = std::filesystem;

namespace {

std::string answer(const std::string& text) {
    const auto result = calc::evaluate(text);
    return result ? result->text : "-";
}

void calculator() {
    CHECK_EQ(answer("2*(3+4)"), "14");
    CHECK_EQ(answer("2+3*4"), "14");
    CHECK_EQ(answer("2^10"), "1024");
    CHECK_EQ(answer("200*10%"), "20");
    CHECK_EQ(answer("sqrt(16)"), "4");
    CHECK_EQ(answer("0.1+0.2"), "0.3");
    CHECK_EQ(answer("10/4"), "2.5");
    CHECK(answer("5 km in mi").starts_with("3.10685"));
    // Not calculations.
    for (const char* text : {"", "7", "firefox", "2+", "(1+2", "1/0", "7-zip"}) CHECK_EQ(answer(text) + " for " + text, std::string("- for ") + text);
}

// Wednesday 16 December 2026, 10:00.
const ical::Civil now = ical::civil(2026, 12, 16, 10 * 3600);

void events() {
    const auto hour = [](double h) { return static_cast<int>(h * 3600); };
    PlannedEvent e = planEvent("dentist tomorrow 14:30 for 45 min @ Main Street 5", now);
    CHECK_EQ(e.title, "dentist");
    CHECK_EQ(e.place, "Main Street 5");
    CHECK(!e.allDay);
    CHECK_EQ(e.start, ical::civil(2026, 12, 17, hour(14.5)));
    CHECK_EQ(e.end, ical::civil(2026, 12, 17, hour(15.25)));

    e = planEvent("lunch fri 12-13", now);
    CHECK_EQ(e.title, "lunch");
    CHECK_EQ(e.start, ical::civil(2026, 12, 18, hour(12)));
    CHECK_EQ(e.end, ical::civil(2026, 12, 18, hour(13)));

    e = planEvent("gym every monday 18:00", now);
    CHECK_EQ(e.title, "gym");
    CHECK_EQ(e.start, ical::civil(2026, 12, 21, hour(18)));
    CHECK(e.rule.find("FREQ=WEEKLY") != std::string::npos);

    e = planEvent("trip 3.7. - 10.7.", now);  // those days are over this year
    CHECK_EQ(e.title, "trip");
    CHECK(e.allDay);
    CHECK_EQ(e.start, ical::civil(2027, 7, 3));
    CHECK_EQ(e.end, ical::civil(2027, 7, 11));
}

void calendars() {
    const std::string text =
        "BEGIN:VCALENDAR\r\nX-WR-CALNAME:Work\r\n"
        "BEGIN:VEVENT\r\nUID:a\r\nSUMMARY:Meeting\\, weekly\r\nDTSTART;TZID=Europe/Helsinki:20261005T090000\r\nDTEND;TZID=Europe/Helsinki:20261005T100000\r\n"
        "RRULE:FREQ=WEEKLY;BYDAY=MO;COUNT=6\r\nEXDATE;TZID=Europe/Helsinki:20261012T090000\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nUID:b\r\nSUMMARY:A title that is fol\r\n ded\r\nDTSTART;VALUE=DATE:20261224\r\nDTEND;VALUE=DATE:20261227\r\nEND:VEVENT\r\n"
        "BEGIN:VEVENT\r\nUID:c\r\nSUMMARY:Last Friday\r\nDTSTART:20261030T120000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=-1FR;UNTIL=20261231T000000Z\r\nEND:VEVENT\r\n"
        "END:VCALENDAR\r\n";
    bool valid = false;
    const ical::Calendar calendar = ical::parse(text, &valid);
    CHECK(valid);
    CHECK_EQ(calendar.name, "Work");
    CHECK_EQ(calendar.events.size(), 3u);
    std::map<std::string, std::vector<std::time_t>> starts;
    std::map<std::string, std::string> titles;
    for (const auto& o : ical::between(calendar, ical::hereAt(ical::civil(2026, 10, 1)), ical::hereAt(ical::civil(2027, 2, 1)))) {
        starts[o.event->uid].push_back(o.start);
        titles[o.event->uid] = o.event->title;
    }
    CHECK_EQ(titles["a"], "Meeting, weekly");
    CHECK_EQ(titles["b"], "A title that is folded");
    // Six Mondays but the one that is called off; 9:00 stays 9:00 when the clocks change (the test runs in Helsinki's time).
    CHECK_EQ(starts["a"].size(), 5u);
    for (const std::time_t at : starts["a"]) {
        std::tm local{};
        localtime_r(&at, &local);
        CHECK_EQ(local.tm_wday * 100 + local.tm_hour, 109);
    }
    CHECK_EQ(starts["b"].size(), 1u);
    CHECK_EQ(starts["c"].size(), 3u);  // 30 October, 27 November, 25 December
    ical::parse("<html>not a calendar</html>", &valid);
    CHECK(!valid);
    // Nothing damaged may end the program.
    for (std::size_t cut = 0; cut < text.size(); cut += 7) ical::between(ical::parse(text.substr(0, cut)), 0, 4102444800);
}

// A page of text-like rows: what a window that scrolls shows, with a heading that stays and a button in the corner.
struct Page {
    static constexpr int width = 360, view = 240, heading = 30;
    int height;
    std::vector<unsigned char> pixels;

    explicit Page(int rows) : height(rows), pixels(static_cast<std::size_t>(rows) * width * 4, 255) {
        std::mt19937 random(7);
        for (int y = 0; y + 14 < height; y += 20)
            for (int x = 10, end = 120 + static_cast<int>(random() % 220); x < end; ++x)
                if (random() % 3)
                    for (int row = 0; row < 12; ++row)
                        if (random() % 2) set(pixels, x, y + row, static_cast<unsigned char>(random() % 120));
    }
    static void set(std::vector<unsigned char>& to, int x, int y, unsigned char value) {
        for (int k = 0; k < 3; ++k) to[(static_cast<std::size_t>(y) * width + static_cast<std::size_t>(x)) * 4 + static_cast<std::size_t>(k)] = value;
    }
    std::vector<unsigned char> at(int top, bool fixed) const {
        const auto from = pixels.begin() + static_cast<std::ptrdiff_t>(top) * width * 4;
        std::vector<unsigned char> out(from, from + static_cast<std::ptrdiff_t>(view) * width * 4);
        if (!fixed) return out;
        for (int y = 0; y < heading; ++y)
            for (int x = 0; x < width; ++x) set(out, x, y, static_cast<unsigned char>(x / 7 % 2 && y > 8 && y < 22 ? 20 : 200));
        return out;
    }
};

// How much of two pictures, from a row on, is not the same.
double different(const std::vector<unsigned char>& a, const std::vector<unsigned char>& b, int from, int rows) {
    std::size_t off = 0;
    const std::size_t begin = static_cast<std::size_t>(from) * Page::width * 4, end = static_cast<std::size_t>(from + rows) * Page::width * 4;
    if (a.size() < end || b.size() < end) return 1;
    for (std::size_t i = begin; i < end; ++i) off += std::abs(a[i] - b[i]) > 8;
    return static_cast<double>(off) / static_cast<double>(end - begin);
}

void stitching() {
    const Page page(1500);
    using Step = Stitcher::Step;
    for (const bool fixed : {false, true}) {
        Stitcher down;
        down.add(page.at(0, fixed), Page::width, Page::view);
        CHECK(down.add(page.at(0, fixed), Page::width, Page::view) == Step::Still);
        int reached = 0;
        for (const int step : {60, 90, 37, 120, 5, 77, 130, 64, 101, 88}) {
            reached += step;
            CHECK(down.add(page.at(reached, fixed), Page::width, Page::view) == Step::Grew);
        }
        CHECK_EQ(down.position(), reached);
        CHECK_EQ(down.height(), reached + Page::view);
        CHECK(down.add(page.at(reached - 100, fixed), Page::width, Page::view) == Step::Back);
        const auto tall = down.take();
        // Below the heading it is the page, without the heading again further down.
        CHECK(different(tall, page.pixels, fixed ? Page::heading : 0, reached + Page::view - Page::heading) < 0.002);
    }
    // From the middle upwards, and then down past where it began.
    Stitcher both;
    for (const int top : {600, 520, 430, 330, 400, 500, 590, 680, 760}) both.add(page.at(top, false), Page::width, Page::view);
    CHECK_EQ(both.height(), 760 - 330 + Page::view);
    const int height = both.height();
    const std::vector<unsigned char> tall = both.take(), part(page.pixels.begin() + 330 * Page::width * 4, page.pixels.end());
    CHECK(different(tall, part, 0, height) < 0.002);
    // Something else altogether is not added.
    Stitcher lost;
    lost.add(page.at(0, false), Page::width, Page::view);
    CHECK(lost.add(page.at(1000, false), Page::width, Page::view) != Step::Grew);
    CHECK_EQ(lost.height(), Page::view);
}

void programs() {
    CHECK_EQ(programName("firefox"), "firefox");
    CHECK_EQ(programName(".firefox-wrapped"), "firefox");
    CHECK_EQ(programName(".hypridle-wrapp"), "hypridle");
    CHECK_EQ(programName(""), "");
    CHECK(isProgram(".gpu-screen-rec", "gpu-screen-recorder"));
    CHECK(isProgram("gpu-screen-reco", "gpu-screen-recorder"));
    CHECK(isProgram(".swayidle-wrapp", "swayidle"));
    CHECK(!isProgram("hypridled", "hypridle"));
    CHECK(!isProgram("gpu", "gpu-screen-recorder"));

    const auto joined = [](const DesktopApp& app, const std::string& file = "") {
        std::string all;
        for (const std::string& one : execArguments(app, file)) all += "[" + one + "]";
        return all;
    };
    DesktopApp app;
    app.name = "Editor";
    app.icon = "edit";
    app.exec = "editor --new %f";
    CHECK_EQ(joined(app), "[editor][--new]");
    CHECK_EQ(joined(app, "/a b.txt"), "[editor][--new][/a b.txt]");
    app.exec = "sh -c \"echo \\\"hi there\\\" 100%%\" %i";
    CHECK_EQ(joined(app), "[sh][-c][echo \"hi there\" 100%][--icon][edit]");

    CHECK_EQ(steamGameIn("steam steam://rungameid/413150"), "413150");
    CHECK_EQ(steamGameIn("firefox"), "");
    CHECK(picturesOfIco({1, 2, 3}).empty());
    CHECK(!imageOfIco({0, 0, 1, 0, 1, 0, 16, 16, 0, 0, 1, 0, 32, 0, 255, 255, 255, 255, 22, 0, 0, 0}));
}

void songs() {
    Lyrics lyrics;
    lyrics.setRunning(true);  // looks for Kaiku, which is nowhere on the empty PATH
    CHECK(!lyrics.parseLyrics("not json"));
    lyrics.parseLyrics(R"({"synced":true,"wordSynced":true,"lines":[
        {"t":1000,"text":"Hello big world","words":[{"t":1000,"text":"Hello "},{"t":1500,"text":"big "},{"t":2000,"text":"world"}]},
        {"t":4000,"text":"こんにちは世界","roman":"konnichiwa sekai","words":[{"t":4000,"text":"こんにちは","roman":"konnichiwa "},{"t":5000,"text":"世界","roman":"sekai"}]}]})");
    const LyricView before = lyrics.view(true, 0.5, true);
    CHECK(before.loaded);
    CHECK_EQ(before.text, "");
    LyricView line = lyrics.view(true, 1.6, true);
    CHECK_EQ(line.text, "Hello big world");
    CHECK_EQ(line.text.substr(0, line.litBytes), "Hello big ");
    line = lyrics.view(true, 4.5, true);
    CHECK_EQ(line.text, "こんにちは世界");
    CHECK_EQ(line.text.substr(0, line.litBytes), "こんにちは");
    const LyricList all = lyrics.list(true, 4.5, true);
    CHECK(all.lines != nullptr);
    if (all.lines) {
        CHECK_EQ(all.lines->text.size(), 2u);
        CHECK_EQ(all.lines->roman[1], "konnichiwa sekai");
    }
    CHECK_EQ(all.index, 1);
    CHECK(!lyrics.view(false, 4.5, true).loaded);
}

void colours() {
    for (const float hue : {20.0f, 110.0f, 264.0f, 330.0f})
        for (const float chroma : {0.02f, 0.12f, 0.3f}) {
            const theme::Scheme s = palette::schemeFor({hue, chroma, true});
            const std::string which = std::format("hue {} chroma {}", hue, chroma);
            CHECK_THAT(palette::contrast(s.onSurface, s.surface) >= 7, which + ": text");
            CHECK_THAT(palette::contrast(s.onSurfaceVariant, s.surfaceContainerHighest) >= 4.5f, which + ": quieter text");
            CHECK_THAT(palette::contrast(s.onPrimary, s.primary) >= 4.5f, which + ": on primary");
            CHECK_THAT(palette::contrast(s.onPrimaryContainer, s.primaryContainer) >= 4.5f, which + ": on primaryContainer");
            CHECK_THAT(palette::contrast(s.onSecondaryContainer, s.secondaryContainer) >= 4.5f, which + ": on secondaryContainer");
        }
    const theme::Color blue = theme::hex(0x7aa2f7);
    const palette::Lch lch = palette::toLch(blue);
    const theme::Color back = palette::fromLch(lch.l, lch.c, lch.h);
    CHECK(std::abs(back.r - blue.r) < 0.01f && std::abs(back.g - blue.g) < 0.01f && std::abs(back.b - blue.b) < 0.01f);
}

void sunset() {
    using namespace std::chrono;
    const double latitude = 60.17, longitude = 24.94;  // Helsinki
    const auto at = [](int month, int day, int hour) { return sun::Clock::time_point(sys_days(year{2026} / month / day) + hours(hour)); };  // UTC
    CHECK(sun::isNight(at(12, 21, 0), latitude, longitude));
    CHECK(!sun::isNight(at(12, 21, 10), latitude, longitude));
    CHECK(!sun::isNight(at(6, 21, 18), latitude, longitude));
    const auto change = sun::nextChange(at(12, 21, 10), latitude, longitude);
    CHECK(change.has_value());
    if (change) CHECK(*change > at(12, 21, 12) && *change < at(12, 21, 15));  // the sun sets at 13:13 UTC
    CHECK(!sun::nextChange(at(6, 21, 10), 89, 0).has_value() || *sun::nextChange(at(6, 21, 10), 89, 0) > at(8, 1, 0));
}

void searches(const fs::path& home) {
    const auto hits = emoji::search("grinning face", 10);
    CHECK(!hits.empty());
    if (!hits.empty()) CHECK_EQ(std::string(hits[0]->name), "grinning face");
    CHECK(emoji::find("😀") != nullptr);
    CHECK(emoji::search("zzzzqqq", 10).empty());

    CHECK_EQ(Words::reversed("abc def", false), "fed cba");
    CHECK_EQ(Words::reversed("abc def", true), "cba fed");
    CHECK_EQ(Files::smallLetters("ÄÖ Report"), "äö report");

    fs::create_directories(home / "Documents/Taxes");
    fs::create_directories(home / ".hidden");
    for (const char* name : {"Documents/Report 2026.pdf", "Documents/Taxes/report.ods", ".hidden/report.txt", "notes.md"}) std::ofstream(home / name) << "x";
    Files files;
    files.search("report", 10);
    for (int i = 0; i < 100 && files.busy(); ++i) {
        pollfd wait{files.fd(), POLLIN, 0};
        poll(&wait, 1, 100);
        files.collect();
    }
    CHECK_EQ(files.found().size(), 2u);
}

void settingsAndBackups(const fs::path& home) {
    Settings& settings = Settings::get();
    for (const Settings::Def& def : settings.defs()) {
        CHECK_THAT(def.def >= def.min && def.def <= def.max, def.key + ": the default is outside the range");
        CHECK_THAT(!def.label.empty(), def.key + ": no name");
        CHECK_THAT(def.choices.empty() || def.choices.size() == static_cast<std::size_t>(def.max - def.min) + 1, def.key + ": not a choice for each value");
    }
    CHECK(settings.overrides().empty());
    const double was = settings.value("notificationSeconds");
    settings.set("notificationSeconds", was + 1);
    CHECK_EQ(settings.value("notificationSeconds"), was + 1);
    settings.set("notificationSeconds", 1e9);
    CHECK(settings.value("notificationSeconds") <= settings.find("notificationSeconds")->max);
    settings.set("notificationSeconds", was + 1);

    const std::string file = (home / "backup.json").string();
    CHECK(backup::save(file).ok);
    settings.reset("notificationSeconds");
    CHECK_EQ(settings.value("notificationSeconds"), was);
    CHECK(backup::load(file).ok);
    settings.reload();
    CHECK_EQ(settings.value("notificationSeconds"), was + 1);
    std::ofstream(home / "broken.json") << "{\"settings\": [";
    CHECK(!backup::load((home / "broken.json").string()).ok);
    settings.reload();
    CHECK_EQ(settings.value("notificationSeconds"), was + 1);
}

void grid() {
    for (const int count : {1, 2, 3, 7, 12, 40}) {
        const OverviewGrid g = overviewGrid(1920, 1080, count, 60, false);
        for (int i = 0; i < count; ++i)
            for (int k = i + 1; k < count; ++k) {
                const Rect a = g.frame(i, 0), b = g.frame(k, 0);
                CHECK_THAT(a.x + a.width <= b.x || b.x + b.width <= a.x || a.y + a.height <= b.y || b.y + b.height <= a.y,
                           std::format("of {} windows, {} and {} overlap", count, i, k));
            }
    }
}

// The parts of the shell take turns, and a round wakes up for each of them.
void rounds() {
    struct Service {
        int pipe[2] = {-1, -1};
        int wanted = -1;
        int fd() const { return pipe[0]; }
        int timeout() const { return wanted; }
    };
    Loop loop;
    std::string turns;
    std::unique_ptr<Service> service;
    loop.before([&] { turns += 'a'; });
    loop.service<Service>(service, [&](Service& it) {
        char byte = 0;
        turns += read(it.fd(), &byte, 1) == 1 ? byte : '?';
    });
    loop.wait([] { return 30; });
    loop.before([&] { turns += 'b'; });
    loop.after([&] { turns += 'z'; });
    pollfd own[] = {{-1, POLLIN, 0}};
    const auto round = [&] {
        turns.clear();
        const auto start = std::chrono::steady_clock::now();
        loop.runBefore();
        CHECK(loop.sleep(own));
        const auto slept = std::chrono::steady_clock::now() - start;
        loop.runArrived();
        loop.runAfter();
        return slept;
    };
    // Nothing there yet: the other part's wait ends the sleep.
    CHECK(round() >= std::chrono::milliseconds(25));
    CHECK(turns == "abz");
    service = std::make_unique<Service>();
    CHECK(pipe(service->pipe) == 0);
    CHECK(write(service->pipe[1], "x", 1) == 1);
    round();
    CHECK(turns == "abxz");
    // Its own wait counts as well, without its being named anywhere else.
    service->wanted = 0;
    CHECK(round() < std::chrono::milliseconds(25));
    CHECK(turns == "abz");
    close(service->pipe[0]);
    close(service->pipe[1]);
    service.reset();
    round();
    CHECK(turns == "abz");
    CHECK(sooner(-1, 5) == 5);
    CHECK(sooner(5, -1) == 5);
    CHECK(sooner(3, 5) == 3);
    CHECK(millisecondsUntil(std::chrono::steady_clock::now() - std::chrono::hours(1)) == 0);
}

// Boxes find their places, and leave when there is no room.
void boxes() {
    using namespace drawing;
    std::string drawn;
    const auto note = [&](const char* name) {
        return Box([&drawn, name](const Rect& r) { drawn += std::format("{} {} {} {} {}; ", name, r.x, r.y, r.width, r.height); });
    };
    const auto put = [&](Box box, const Rect& at) {
        drawn.clear();
        box.fit(at.height);
        box.place(at);
        return drawn;
    };
    // What grows shares what the others and the gaps leave; what has a height is in the middle.
    CHECK(put(row(note("a").wide(20).tall(10), note("b").grow(1), note("c").grow(3)).spaced(5).padded(5), {100, 0, 120, 40}) ==
          "a 105 15 20 10; b 130 5 20 30; c 155 5 60 30; ");
    // A box is drawn before what is in it.
    CHECK(put(column(note("a").tall(10), note("b").tall(20).wide(8).side(Box::Side::End)).drawn([&](const Rect&) { drawn += "under; "; }), {0, 0, 50, 90}) ==
          "under; a 0 0 50 10; b 42 10 8 20; ");
    // One that is not there takes no gap.
    CHECK(put(column(note("a").tall(10), when(false, [&] { return note("b").tall(10); }), note("c").tall(10)).spaced(4), {0, 0, 9, 90}) == "a 0 0 9 10; c 0 14 9 10; ");
    // They leave in their order, however deep they are, and no more of them than it takes.
    const auto page = [&] {
        return column(note("a").tall(10), note("b").tall(10).leaves(2), column(note("c").tall(10), note("d").tall(10).leaves(1)), note("e").tall(10).leaves(3));
    };
    Box whole = page();
    whole.fit(1000);
    CHECK(whole.height() == 50);
    CHECK(put(page(), {0, 0, 1, 50}) == "a 0 0 1 10; b 0 10 1 10; c 0 20 1 10; d 0 30 1 10; e 0 40 1 10; ");
    CHECK(put(page(), {0, 0, 1, 49}) == "a 0 0 1 10; b 0 10 1 10; c 0 20 1 10; e 0 30 1 10; ");
    CHECK(put(page(), {0, 0, 1, 30}) == "a 0 0 1 10; c 0 10 1 10; e 0 20 1 10; ");
    CHECK(put(page(), {0, 0, 1, 5}) == "a 0 0 1 10; c 0 10 1 10; ");
    // A row that is cut off ends before the first that does not fit.
    CHECK(put(row(note("a").wide(10), note("b").wide(10), note("c").wide(10)).spaced(5).clipped(), {0, 0, 30, 5}) == "a 0 0 10 5; b 15 0 10 5; ");
    // A list scrolls until its last row is in view and no further, also when its rows are not equally tall.
    const auto list = [&](int scrolled) {
        drawn.clear();
        std::vector<Box> rows;
        for (const auto& [name, tall] : {std::pair{"a", 10.0f}, {"b", 10.0f}, {"c", 30.0f}, {"d", 10.0f}}) rows.push_back(note(name).tall(tall));
        return placeList(std::move(rows), {0, 100, 5, 45}, 2, scrolled);
    };
    CHECK(list(0) == 2);
    CHECK(drawn == "a 0 100 5 10; b 0 112 5 10; ");
    CHECK(list(9) == 2);
    CHECK(drawn == "c 0 100 5 30; d 0 132 5 10; ");
    CHECK(placeList({}, {0, 0, 5, 45}, 2, 3) == 0);
    // A heading goes with the row after it, and a first row that does not fit shows only when it has to.
    const auto headed = [&](float room, int least) {
        drawn.clear();
        std::vector<Box> rows;
        rows.push_back(note("a").tall(10));
        rows.push_back(note("head").tall(10).leads());
        rows.push_back(note("b").tall(20));
        placeList(std::move(rows), {0, 0, 5, room}, 0, 0, least);
        return drawn;
    };
    CHECK(headed(40, 1) == "a 0 0 5 10; head 0 10 5 10; b 0 20 5 20; ");
    CHECK(headed(8, 1) == "a 0 0 5 10; ");
    CHECK(headed(25, 1) == "a 0 0 5 10; ");
    CHECK(headed(8, 0).empty());
    // What is not to be seen keeps its place, and nothing inside it is drawn.
    CHECK(put(column(column(note("a").tall(10)).seen([](const Rect&) { return false; }), note("b").tall(10)), {0, 0, 9, 90}) == "b 0 10 9 10; ");
}

}  // namespace

int main() {
    // A home of its own: nothing of whoever runs this is read or changed.
    char folder[] = "/tmp/newshell-tests-XXXXXX";
    if (!mkdtemp(folder)) return 1;
    const fs::path home = folder;
    setenv("HOME", folder, 1);
    for (const char* name : {"XDG_STATE_HOME", "XDG_DATA_HOME", "XDG_CONFIG_HOME", "XDG_CACHE_HOME"}) unsetenv(name);
    unsetenv("XDG_RUNTIME_DIR");
    setenv("PATH", "/nonexistent", 1);
    setenv("TZ", "Europe/Helsinki", 1);
    tzset();

    calculator();
    events();
    calendars();
    stitching();
    programs();
    songs();
    colours();
    sunset();
    searches(home);
    settingsAndBackups(home);
    grid();
    rounds();
    boxes();

    std::error_code error;
    fs::remove_all(home, error);
    return finish("logic");
}
