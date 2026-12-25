#include "agenda.hpp"

#include <curl/curl.h>
#include <sys/eventfd.h>
#include <sys/stat.h>
#include <unistd.h>

#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <iterator>
#include <nlohmann/json.hpp>
#include <random>

namespace fs = std::filesystem;
using Json = nlohmann::json;

namespace {

constexpr std::time_t refreshEvery = 60 * 60;  // subscriptions
constexpr std::time_t retryAfter = 5 * 60;
constexpr std::time_t lookEvery = 60;  // at files, whether they changed
constexpr std::size_t maxBytes = std::size_t{32} << 20;
constexpr std::size_t mostCalendars = 40;

std::string place(const char* variable, const char* otherwise) {
    const char* chosen = std::getenv(variable);
    const char* home = std::getenv("HOME");
    return (chosen && *chosen ? std::string(chosen) : std::string(home ? home : "") + otherwise) + "/newshell";
}
std::string listFile() { return place("XDG_STATE_HOME", "/.local/state") + "/calendars.json"; }
std::string ownFile() { return place("XDG_DATA_HOME", "/.local/share") + "/calendar.ics"; }
std::string keptFile(const std::string& address) {
    return place("XDG_CACHE_HOME", "/.cache") + std::format("/calendars/{:016x}.ics", std::hash<std::string>{}(address));
}

bool remote(const std::string& address) { return address.starts_with("https://") || address.starts_with("http://"); }

std::string readAll(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

// Only for the user's own eyes: an address can be a key to a calendar.
bool writePrivate(const std::string& path, const std::string& text) {
    std::error_code error;
    fs::create_directories(fs::path(path).parent_path(), error);
    const std::string temporary = path + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc | std::ios::binary);
        if (!out) return false;
        fs::permissions(temporary, fs::perms::owner_read | fs::perms::owner_write, error);
        out << text;
        out.flush();
        if (!out) return false;
    }
    fs::rename(temporary, path, error);
    return !error;
}

struct Download {
    std::string bytes;
    const std::atomic<bool>* abort;
};

// What went wrong, or "".
std::string fetch(const std::string& url, const std::atomic<bool>& abort, std::string& out) {
    CURL* curl = curl_easy_init();
    if (!curl) return "Out of memory";
    Download result{{}, &abort};
    const auto onData = +[](char* data, std::size_t size, std::size_t count, void* user) -> std::size_t {
        auto& download = *static_cast<Download*>(user);
        if (download.bytes.size() + size * count > maxBytes) return 0;
        download.bytes.append(data, size * count);
        return size * count;
    };
    const auto onProgress = +[](void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) { return static_cast<Download*>(user)->abort->load() ? 1 : 0; };
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, url.starts_with("https") ? "https" : "http,https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 5L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 10L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 60L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewShell/" NEWSHELL_VERSION);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &result);
    const CURLcode code = curl_easy_perform(curl);
    long status = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &status);
    curl_easy_cleanup(curl);
    if (code == CURLE_HTTP_RETURNED_ERROR) return std::format("The server answered {}", status);
    if (code != CURLE_OK) return curl_easy_strerror(code);
    out = std::move(result.bytes);
    return {};
}

// The files a path stands for.
std::vector<std::string> filesOf(const std::string& path) {
    std::error_code error;
    if (!fs::is_directory(path, error)) return {path};
    std::vector<std::string> out;
    fs::recursive_directory_iterator walk(path, fs::directory_options::skip_permission_denied, error);
    for (; !error && walk != fs::recursive_directory_iterator() && out.size() < 20000; walk.increment(error)) {
        if (walk->path().filename().string().starts_with('.')) {
            if (walk->is_directory(error)) walk.disable_recursion_pending();
            continue;
        }
        if (walk.depth() > 3) walk.disable_recursion_pending();
        if (walk->path().extension() == ".ics") out.push_back(walk->path().string());
    }
    std::ranges::sort(out);
    return out;
}

std::string signatureOf(const std::vector<std::string>& files) {
    std::size_t sum = files.size();
    const auto stir = [&](std::uint64_t value) { sum = (sum ^ value) * 1099511628211ULL; };
    for (const std::string& file : files) {
        struct stat info {};
        if (stat(file.c_str(), &info) != 0) continue;
        stir(std::hash<std::string>{}(file));
        stir(static_cast<std::uint64_t>(info.st_size));
        stir(static_cast<std::uint64_t>(info.st_mtim.tv_sec));
        stir(static_cast<std::uint64_t>(info.st_mtim.tv_nsec));
        stir(info.st_ino);
    }
    return std::format("{:x}", sum);
}

// How an address goes by while its calendar has not said its name.
std::string briefName(const std::string& address) {
    if (!remote(address)) {
        std::string name = fs::path(address).filename().string();
        if (name.empty()) name = fs::path(address).parent_path().filename().string();
        return name.ends_with(".ics") ? name.substr(0, name.size() - 4) : name;
    }
    std::string host = address.substr(address.find("//") + 2);
    host.resize(std::min(host.find_first_of("/?"), host.size()));
    if (const std::size_t at = host.rfind('@'); at != std::string::npos) host.erase(0, at + 1);
    return host;
}

}  // namespace

Agenda::Agenda() {
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    load();
    thread_ = std::thread([this] { work(); });
}

Agenda::~Agenda() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    abort_ = true;
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (event_ >= 0) close(event_);
}

// ---- The list of calendars ------------------------------------------------------------------------

void Agenda::load() {
    calendars_.clear();
    calendars_.emplace_back();
    calendars_.front().source.name = "My calendar";
    const Json json = Json::parse(readAll(listFile()), nullptr, false);
    if (json.is_object()) {
        if (const auto list = json.find("calendars"); list != json.end() && list->is_array())
            for (const Json& item : *list) {
                if (!item.is_object() || calendars_.size() > mostCalendars) continue;
                const auto address = item.find("address"), name = item.find("name");
                if (address == item.end() || !address->is_string() || address->get<std::string>().empty()) continue;
                Calendar calendar;
                calendar.source.address = address->get<std::string>();
                calendar.source.name = name != item.end() && name->is_string() ? name->get<std::string>() : briefName(calendar.source.address);
                calendars_.push_back(std::move(calendar));
            }
        if (const auto list = json.find("reminded"); list != json.end() && list->is_object())
            for (const auto& [key, at] : list->items())
                if (at.is_number_integer()) reminded_[key] = at.get<std::time_t>();
    }
    readOwn();
    // Subscriptions show what was kept until the new one is there.
    for (Calendar& calendar : calendars_)
        if (!calendar.source.address.empty() && remote(calendar.source.address)) ask(calendar, true);
    changed();
}

void Agenda::reload() {
    load();
    update(true);
}

void Agenda::save() const {
    Json list = Json::array();
    for (const Calendar& calendar : calendars_)
        if (!calendar.source.address.empty()) list.push_back({{"address", calendar.source.address}, {"name", calendar.source.name}});
    Json reminded = Json::object();
    for (const auto& [key, at] : reminded_) reminded[key] = at;
    writePrivate(listFile(), Json{{"calendars", list}, {"reminded", reminded}}.dump(1, ' ', false, Json::error_handler_t::replace) + "\n");
}

void Agenda::changed() {
    ++revision_;
    shown_.clear();
    for (Calendar& calendar : calendars_) {
        calendar.source.loaded = calendar.data != nullptr;
        calendar.source.events = calendar.data ? static_cast<int>(calendar.data->events.size()) : 0;
        shown_.push_back(calendar.source);
    }
}

std::string Agenda::subscribe(const std::string& typed) {
    std::string address = typed;
    if (address.starts_with("webcals://")) address = "https://" + address.substr(10);
    else if (address.starts_with("webcal://")) address = "https://" + address.substr(9);
    else if (address.starts_with("file://")) address = address.substr(7);
    if (address.starts_with("~/"))
        if (const char* home = std::getenv("HOME")) address = home + address.substr(1);
    if (!remote(address)) {
        std::error_code error;
        if (!address.starts_with('/')) return "An address starts with https:// or webcal://, a file with / or ~/";
        if (!fs::exists(address, error)) return "There is no such file or folder";
        while (address.size() > 1 && address.ends_with('/')) address.pop_back();
        if (address == ownFile()) return "That is the shell's own calendar";
    }
    if (std::ranges::any_of(calendars_, [&](const Calendar& c) { return c.source.address == address; })) return "It is there already";
    if (calendars_.size() > mostCalendars) return "That is one calendar too many";
    Calendar calendar;
    calendar.source.address = address;
    calendar.source.name = briefName(address);
    calendars_.push_back(std::move(calendar));
    ask(calendars_.back());
    save();
    changed();
    return {};
}

void Agenda::unsubscribe(const std::string& address) {
    if (address.empty()) return;
    std::erase_if(calendars_, [&](const Calendar& c) { return c.source.address == address; });
    std::error_code error;
    if (remote(address)) fs::remove(keptFile(address), error);
    save();
    changed();
}

// ---- Fetching and reading ---------------------------------------------------------------------------

void Agenda::ask(Calendar& calendar, bool cached) {
    if (!cached) {
        if (calendar.asked) return;
        calendar.asked = true;
    }
    {
        std::lock_guard lock(mutex_);
        jobs_.push_back({calendar.source.address, calendar.signature, cached});
    }
    wake_.notify_one();
}

Agenda::Answer Agenda::look(const Job& job) {
    Answer answer;
    answer.address = job.address;
    answer.cached = job.cached;
    const auto read = [&](const std::string& text) {
        bool valid = false;
        auto calendar = std::make_shared<ical::Calendar>(ical::parse(text, &valid));
        if (valid) answer.data = std::move(calendar);
        return valid;
    };
    if (remote(job.address)) {
        const std::string kept = keptFile(job.address);
        if (job.cached) {
            answer.unchanged = !read(readAll(kept));
            return answer;
        }
        std::string text;
        answer.problem = fetch(job.address, abort_, text);
        if (!answer.problem.empty()) return answer;
        answer.signature = std::format("{:x}", std::hash<std::string>{}(text));
        if (answer.signature == job.signature) answer.unchanged = true;
        else if (!read(text)) answer.problem = "That address does not give a calendar";
        else writePrivate(kept, text);
        return answer;
    }
    const std::vector<std::string> files = filesOf(job.address);
    answer.signature = signatureOf(files);
    if (answer.signature == job.signature) {
        answer.unchanged = true;
        return answer;
    }
    auto whole = std::make_shared<ical::Calendar>();
    bool any = false;
    std::size_t bytes = 0;
    for (const std::string& file : files) {
        const std::string text = readAll(file);
        bytes += text.size();
        if (bytes > maxBytes || abort_) break;
        bool valid = false;
        ical::Calendar one = ical::parse(text, &valid);
        any |= valid;
        if (files.size() == 1) whole->name = one.name;
        std::ranges::move(one.events, std::back_inserter(whole->events));
        whole->zones.merge(one.zones);
    }
    std::error_code error;
    if (any || fs::is_directory(job.address, error)) answer.data = std::move(whole);
    else answer.problem = fs::exists(job.address, error) ? "That file is not a calendar" : "The file is gone";
    return answer;
}

void Agenda::work() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
            if (stopping_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        Answer answer = look(job);
        {
            std::lock_guard lock(mutex_);
            answers_.push_back(std::move(answer));
        }
        const std::uint64_t one = 1;
        [[maybe_unused]] const auto written = write(event_, &one, sizeof one);
    }
}

bool Agenda::collect() {
    std::uint64_t count = 0;
    [[maybe_unused]] const auto got = read(event_, &count, sizeof count);
    std::deque<Answer> answers;
    {
        std::lock_guard lock(mutex_);
        answers.swap(answers_);
    }
    bool any = false, renamed = false;
    for (Answer& answer : answers) {
        const auto calendar = std::ranges::find_if(calendars_, [&](const Calendar& c) { return !c.source.address.empty() && c.source.address == answer.address; });
        if (calendar == calendars_.end()) continue;
        if (answer.cached) {
            // The fetched one may have been quicker.
            if (!answer.data || calendar->data) continue;
        } else {
            calendar->asked = false;
            const bool far = remote(answer.address);
            calendar->due = std::time(nullptr) + (!far ? lookEvery : answer.problem.empty() ? refreshEvery : retryAfter);
            if (calendar->source.problem != answer.problem) {
                calendar->source.problem = answer.problem;
                any = true;
                // The address stays out of the log: it can be a key.
                if (!answer.problem.empty()) std::fprintf(stderr, "calendar \"%s\": %s\n", calendar->source.name.c_str(), answer.problem.c_str());
            }
            if (!answer.problem.empty() && !far) calendar->data.reset(), calendar->signature.clear();
            if (answer.unchanged || !answer.problem.empty()) continue;
            calendar->signature = answer.signature;
        }
        calendar->data = std::move(answer.data);
        if (!calendar->data->name.empty() && calendar->data->name != calendar->source.name) {
            calendar->source.name = calendar->data->name;
            renamed = true;
        }
        any = true;
    }
    if (renamed) save();
    if (any) changed();
    return any;
}

void Agenda::readOwn() {
    Calendar& own = calendars_.front();
    const std::string signature = signatureOf({ownFile()});
    if (own.data && signature == own.signature) return;
    own.signature = signature;
    own.data = std::make_shared<ical::Calendar>(ical::parse(readAll(ownFile())));
    changed();
}

void Agenda::update(bool now) {
    const std::time_t clock = std::time(nullptr);
    if (now) {
        // Opened again and again, it looks once.
        const auto steady = std::chrono::steady_clock::now();
        if (steady - looked_ < std::chrono::seconds(2)) return;
        looked_ = steady;
    }
    Calendar& own = calendars_.front();
    if (now || clock >= own.due || own.due > clock + lookEvery) {
        own.due = clock + lookEvery;
        readOwn();
    }
    for (Calendar& calendar : calendars_) {
        if (calendar.source.address.empty()) continue;
        const bool far = remote(calendar.source.address);
        // A clock that was set back must not put it off for years.
        const bool due = clock >= calendar.due || calendar.due > clock + refreshEvery;
        if (due || (now && (!far || !calendar.source.problem.empty()))) ask(calendar);
    }
}

// ---- What is on ---------------------------------------------------------------------------------------

std::vector<Agenda::Entry> Agenda::between(std::time_t from, std::time_t to) const {
    std::vector<Entry> out;
    for (std::size_t i = 0; i < calendars_.size(); ++i) {
        const Calendar& calendar = calendars_[i];
        if (!calendar.data) continue;
        for (const ical::Occurrence& one : ical::between(*calendar.data, from, to)) {
            Entry entry;
            entry.title = one.event->title.empty() ? "Untitled" : one.event->title;
            entry.place = one.event->place;
            entry.calendar = calendar.source.name;
            entry.uid = one.event->uid;
            entry.start = one.start;
            entry.end = one.end;
            entry.allDay = one.event->allDay();
            entry.own = i == 0;
            entry.repeats = one.event->rule.every != ical::Rule::Every::Never;
            entry.source = static_cast<int>(i);
            entry.alarms = one.event->alarms;
            out.push_back(std::move(entry));
        }
    }
    std::ranges::stable_sort(out, [](const Entry& a, const Entry& b) {
        if (a.start != b.start) return a.start < b.start;
        if (a.allDay != b.allDay) return a.allDay;
        return a.title < b.title;
    });
    return out;
}

std::vector<Agenda::Entry> Agenda::onDay(std::chrono::sys_days day) const {
    const auto at = [](std::chrono::sys_days d) { return ical::hereAt(static_cast<ical::Civil>(d.time_since_epoch().count()) * 86400); };
    std::vector<Entry> out = between(at(day), at(day + std::chrono::days{1}));
    std::ranges::stable_partition(out, [](const Entry& entry) { return entry.allDay; });
    return out;
}

const std::vector<std::vector<int>>& Agenda::marks(std::chrono::sys_days first) const {
    if (markedFor_ == revision_ && marked_ == first) return marks_;
    markedFor_ = revision_;
    marked_ = first;
    marks_.assign(42, {});
    std::vector<std::time_t> edges;
    for (int i = 0; i <= 42; ++i) edges.push_back(ical::hereAt(static_cast<ical::Civil>((first + std::chrono::days{i}).time_since_epoch().count()) * 86400));
    for (const Entry& entry : between(edges.front(), edges.back())) {
        for (std::size_t i = 0; i < 42; ++i) {
            const bool on = entry.start < edges[i + 1] && (entry.end > edges[i] || (entry.end == entry.start && entry.start >= edges[i]));
            auto& day = marks_[i];
            if (on && day.size() < 3 && std::ranges::find(day, entry.source) == day.end()) day.push_back(entry.source);
        }
    }
    return marks_;
}

// ---- The own calendar -------------------------------------------------------------------------------------

bool Agenda::add(const PlannedEvent& event) {
    std::string text = readAll(ownFile());
    const auto end = [&] { return text.rfind("END:VCALENDAR"); };
    if (end() == std::string::npos) {
        // Something else in its place is not written over.
        if (text.find_first_not_of(" \r\n\t") != std::string::npos) return false;
        text = "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//NewShell//Calendar//EN\r\nX-WR-CALNAME:My calendar\r\nEND:VCALENDAR\r\n";
    }
    const auto written = [&](ical::Civil at, bool date) {
        const std::chrono::sys_days day{std::chrono::days{at / 86400}};
        const std::chrono::year_month_day ymd{day};
        std::string out = std::format("{:04}{:02}{:02}", static_cast<int>(ymd.year()), static_cast<unsigned>(ymd.month()), static_cast<unsigned>(ymd.day()));
        if (!date) out += std::format("T{:02}{:02}{:02}", at % 86400 / 3600, at % 3600 / 60, at % 60);
        return out;
    };
    std::random_device random;
    const std::time_t now = std::time(nullptr);
    std::string block = ical::line("BEGIN:VEVENT") + ical::line(std::format("UID:{:x}-{:08x}{:08x}@newshell", now, random(), random())) +
                        ical::line("DTSTAMP:" + written(now, false) + "Z");
    // The time on the wall, wherever that is: what was typed is what it says after a journey too.
    const char* kind = event.allDay ? ";VALUE=DATE:" : ":";
    block += ical::line(std::string("DTSTART") + kind + written(event.start, event.allDay));
    block += ical::line(std::string("DTEND") + kind + written(event.end, event.allDay));
    if (!event.rule.empty()) block += ical::line("RRULE:" + event.rule);
    block += ical::line("SUMMARY:" + ical::escaped(event.title));
    if (!event.place.empty()) block += ical::line("LOCATION:" + ical::escaped(event.place));
    block += ical::line("END:VEVENT");
    text.insert(end(), block);
    if (!writePrivate(ownFile(), text)) return false;
    readOwn();
    return true;
}

bool Agenda::remove(const std::string& uid) {
    const std::string text = readAll(ownFile());
    std::string out;
    bool found = false;
    for (std::size_t at = 0; at < text.size();) {
        std::size_t begin = text.find("BEGIN:VEVENT", at);
        std::size_t stop = begin == std::string::npos ? begin : text.find("END:VEVENT", begin);
        if (stop == std::string::npos) {
            out += text.substr(at);
            break;
        }
        stop = std::min(text.find('\n', stop), text.size() - 1) + 1;
        const std::string block = text.substr(begin, stop - begin);
        const ical::Calendar one = ical::parse(block);
        out += text.substr(at, begin - at);
        if (!one.events.empty() && one.events.front().uid == uid) found = true;
        else out += block;
        at = stop;
    }
    if (!found || !writePrivate(ownFile(), out)) return false;
    readOwn();
    return true;
}

// ---- Reminders ------------------------------------------------------------------------------------------------

namespace {
constexpr std::time_t planAhead = 26 * 3600;
constexpr std::time_t late = 5 * 60;  // one missed by more than this after the start is not worth a word
}  // namespace

void Agenda::plan(int usual) {
    due_.clear();
    const std::time_t now = std::time(nullptr);
    plannedAt_ = now;
    plannedFor_ = revision_;
    usual_ = usual;
    if (usual <= 0) return;
    // A reminder can come weeks before its event.
    std::time_t longest = usual * 60;
    for (const Calendar& calendar : calendars_)
        if (calendar.data)
            for (const ical::Event& event : calendar.data->events)
                for (const int before : event.alarms) longest = std::max<std::time_t>(longest, before);
    for (Entry& entry : between(now - 3600, now + planAhead + longest)) {
        std::vector<int> before = entry.alarms;
        if (before.empty() && !entry.allDay) before.push_back(usual * 60);
        for (const int seconds : before) {
            const std::time_t at = entry.start - seconds;
            // The start of a day is over soon; a reminder during that day is still good.
            if (at > now + planAhead || (entry.allDay ? entry.end <= now : entry.start + std::max<std::time_t>(0, -seconds) < now - late)) continue;
            std::string key = std::format("{}|{}|{}", entry.uid.empty() ? entry.title : entry.uid, entry.start, seconds);
            if (!reminded_.contains(key)) due_.push_back({at, std::move(key), entry});
        }
    }
    std::ranges::stable_sort(due_, {}, &Due::at);
}

std::vector<Agenda::Reminder> Agenda::takeReminders(int usual) {
    const std::time_t now = std::time(nullptr);
    if (plannedFor_ != revision_ || usual != usual_ || now - plannedAt_ > 3600 || now < plannedAt_) plan(usual);
    std::vector<Reminder> out;
    while (!due_.empty() && due_.front().at <= now) {
        Due one = std::move(due_.front());
        due_.erase(due_.begin());
        const bool over = one.entry.allDay ? one.entry.end <= now : one.entry.start < now - late && one.at < now - late;
        if (over) continue;
        reminded_[one.key] = one.entry.end;
        // Two for the same event at once (after a sleep) are one.
        if (std::ranges::none_of(out, [&](const Reminder& r) { return r.entry.uid == one.entry.uid && r.entry.start == one.entry.start; }))
            out.push_back({std::move(one.entry), 0});
        out.back().left = out.back().entry.start - now;
    }
    if (!out.empty()) {
        std::erase_if(reminded_, [&](const auto& item) { return item.second < now - 2 * 86400; });
        save();
    }
    return out;
}

int Agenda::timeout() const {
    // Seconds, by the clock on the wall; the shell wakes up each minute anyway.
    const std::time_t now = std::time(nullptr);
    std::time_t next = now + 3600;
    for (const Calendar& calendar : calendars_)
        if (!calendar.asked && !calendar.source.address.empty()) next = std::min(next, calendar.due);
    if (!due_.empty()) next = std::min(next, due_.front().at);
    return static_cast<int>(std::clamp<std::time_t>(next - now, 0, 3600)) * 1000;
}
