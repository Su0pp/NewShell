#include "weather.hpp"

#include <curl/curl.h>
#include <sys/eventfd.h>
#include <unistd.h>

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <format>
#include <fstream>
#include <nlohmann/json.hpp>
#include <sstream>

using Json = nlohmann::json;

namespace {

constexpr auto refreshEvery = std::chrono::minutes(20);
constexpr auto retryAfter = std::chrono::minutes(2);
constexpr std::time_t keepFor = 3 * 60 * 60;  // an older report is not shown
constexpr std::size_t maxBytes = 1 << 20;

std::string stateFile() {
    const char* state = std::getenv("XDG_STATE_HOME");
    const char* home = std::getenv("HOME");
    const std::string dir = state && *state ? std::string(state) : std::string(home ? home : "") + "/.local/state";
    return dir + "/newshell/weather.json";
}

// The servers can be pointed elsewhere (the tests use a local one).
std::string base(const char* variable, const char* fallback) {
    const char* value = std::getenv(variable);
    return value && *value ? value : fallback;
}

struct Download {
    std::string bytes;
    const std::atomic<bool>* abort;
};

std::size_t onData(char* data, std::size_t size, std::size_t count, void* user) {
    auto& download = *static_cast<Download*>(user);
    const std::size_t length = size * count;
    if (download.bytes.size() + length > maxBytes) return 0;
    download.bytes.append(data, length);
    return length;
}

int onProgress(void* user, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return static_cast<Download*>(user)->abort->load() ? 1 : 0;
}

bool fetch(const std::string& url, const std::atomic<bool>& abort, std::string& out) {
    CURL* curl = curl_easy_init();
    if (!curl) return false;
    Download result{{}, &abort};
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_PROTOCOLS_STR, "http,https");
    curl_easy_setopt(curl, CURLOPT_REDIR_PROTOCOLS_STR, "https");
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
    curl_easy_setopt(curl, CURLOPT_MAXREDIRS, 3L);
    curl_easy_setopt(curl, CURLOPT_FAILONERROR, 1L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 8L);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, 20L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_USERAGENT, "NewShell/" NEWSHELL_VERSION);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, onData);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &result);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, onProgress);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, &result);
    const CURLcode code = curl_easy_perform(curl);
    curl_easy_cleanup(curl);
    if (code != CURLE_OK) return false;
    out = std::move(result.bytes);
    return true;
}

std::string escaped(const std::string& text) {
    CURL* curl = curl_easy_init();
    if (!curl) return {};
    char* value = curl_easy_escape(curl, text.c_str(), static_cast<int>(text.size()));
    std::string out = value ? value : "";
    curl_free(value);
    curl_easy_cleanup(curl);
    return out;
}

double number(const Json& json, const char* key) {
    const auto it = json.find(key);
    return it != json.end() && it->is_number() ? it->get<double>() : 0.0;
}

// Open-Meteo's answer to a report. False if it does not look like one.
bool parse(const std::string& body, Weather::Report& report) {
    const Json json = Json::parse(body, nullptr, false);
    if (json.is_discarded() || !json.is_object() || !json.contains("current")) return false;
    const Json& now = json.at("current");
    if (!now.is_object() || !now.contains("temperature_2m") || !now.at("temperature_2m").is_number()) return false;
    report.temperature = number(now, "temperature_2m");
    report.feels = now.contains("apparent_temperature") ? number(now, "apparent_temperature") : report.temperature;
    report.code = static_cast<int>(number(now, "weather_code"));
    report.day = !now.contains("is_day") || number(now, "is_day") != 0;
    report.wind = number(now, "wind_speed_10m");
    report.days.clear();
    if (json.contains("daily") && json.at("daily").is_object()) {
        const Json& daily = json.at("daily");
        const auto list = [&](const char* key) -> const Json* {
            const auto it = daily.find(key);
            return it != daily.end() && it->is_array() ? &*it : nullptr;
        };
        const Json* dates = list("time");
        const Json* codes = list("weather_code");
        const Json* highs = list("temperature_2m_max");
        const Json* lows = list("temperature_2m_min");
        const Json* rains = list("precipitation_probability_max");
        if (dates && codes && highs && lows) {
            const std::size_t n = std::min({dates->size(), codes->size(), highs->size(), lows->size()});
            for (std::size_t i = 0; i < n; ++i) {
                Weather::Day day;
                std::tm tm{};
                int y = 0, m = 0, d = 0;
                if ((*dates)[i].is_string() && std::sscanf((*dates)[i].get<std::string>().c_str(), "%d-%d-%d", &y, &m, &d) == 3) {
                    tm.tm_year = y - 1900;
                    tm.tm_mon = m - 1;
                    tm.tm_mday = d;
                    tm.tm_isdst = -1;
                    day.date = std::mktime(&tm);
                }
                day.code = (*codes)[i].is_number() ? (*codes)[i].get<int>() : 0;
                day.high = (*highs)[i].is_number() ? (*highs)[i].get<double>() : 0;
                day.low = (*lows)[i].is_number() ? (*lows)[i].get<double>() : 0;
                day.rain = rains && i < rains->size() && (*rains)[i].is_number() ? (*rains)[i].get<int>() : 0;
                report.days.push_back(day);
            }
        }
    }
    report.hours.clear();
    if (json.contains("hourly") && json.at("hourly").is_object()) {
        const Json& hourly = json.at("hourly");
        const auto list = [&](const char* key) -> const Json* {
            const auto it = hourly.find(key);
            return it != hourly.end() && it->is_array() ? &*it : nullptr;
        };
        const Json* times = list("time");
        const Json* temperatures = list("temperature_2m");
        const Json* codes = list("weather_code");
        const Json* rains = list("precipitation_probability");
        const Json* days = list("is_day");
        if (times && temperatures && codes) {
            const std::size_t n = std::min({times->size(), temperatures->size(), codes->size()});
            for (std::size_t i = 0; i < n; ++i) {
                Weather::Hour hour;
                std::tm tm{};
                int y = 0, m = 0, d = 0, h = 0, minute = 0;
                if (!(*times)[i].is_string() ||
                    std::sscanf((*times)[i].get<std::string>().c_str(), "%d-%d-%dT%d:%d", &y, &m, &d, &h, &minute) < 4)
                    continue;
                tm.tm_year = y - 1900;
                tm.tm_mon = m - 1;
                tm.tm_mday = d;
                tm.tm_hour = h;
                tm.tm_isdst = -1;
                hour.time = std::mktime(&tm);
                hour.temperature = (*temperatures)[i].is_number() ? (*temperatures)[i].get<double>() : 0;
                hour.code = (*codes)[i].is_number() ? (*codes)[i].get<int>() : 0;
                hour.rain = rains && i < rains->size() && (*rains)[i].is_number() ? (*rains)[i].get<int>() : 0;
                hour.day = !days || i >= days->size() || !(*days)[i].is_number() || (*days)[i].get<int>() != 0;
                report.hours.push_back(hour);
            }
        }
    }
    report.valid = true;
    return true;
}

}  // namespace

Weather::Weather() {
    event_ = eventfd(0, EFD_CLOEXEC | EFD_NONBLOCK);
    load();
    thread_ = std::thread([this] { work(); });
}

Weather::~Weather() {
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    abort_ = true;
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
    if (event_ >= 0) close(event_);
}

void Weather::signal() {
    const std::uint64_t one = 1;
    [[maybe_unused]] const auto written = write(event_, &one, sizeof one);
}

void Weather::work() {
    for (;;) {
        Job job;
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return stopping_ || !jobs_.empty(); });
            if (stopping_) return;
            job = std::move(jobs_.front());
            jobs_.pop_front();
        }
        Answer answer;
        answer.search = job.search;
        std::string body;
        if (job.search) {
            answer.name = job.name;
            const std::string url = base("NEWSHELL_GEOCODE_URL", "https://geocoding-api.open-meteo.com/v1/search") +
                                    "?count=6&language=en&format=json&name=" + escaped(job.name);
            if (fetch(url, abort_, body)) {
                const Json json = Json::parse(body, nullptr, false);
                answer.ok = !json.is_discarded() && json.is_object();
                if (answer.ok && json.contains("results") && json.at("results").is_array()) {
                    for (const Json& item : json.at("results")) {
                        if (!item.is_object() || !item.contains("latitude") || !item.contains("longitude")) continue;
                        Place place;
                        place.name = item.value("name", "");
                        place.region = item.value("admin1", "");
                        place.country = item.value("country", "");
                        place.latitude = number(item, "latitude");
                        place.longitude = number(item, "longitude");
                        answer.places.push_back(std::move(place));
                    }
                }
            }
        } else {
            const std::string url = std::format(
                "{}?latitude={:.4f}&longitude={:.4f}&timezone=auto&forecast_days=6"
                "&current=temperature_2m,apparent_temperature,weather_code,is_day,wind_speed_10m"
                "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max"
                "&hourly=temperature_2m,weather_code,precipitation_probability,is_day",
                base("NEWSHELL_WEATHER_URL", "https://api.open-meteo.com/v1/forecast"), job.latitude,
                job.longitude);
            if (fetch(url, abort_, body) && parse(body, answer.report)) {
                answer.ok = true;
                answer.report.latitude = job.latitude;
                answer.report.longitude = job.longitude;
                answer.report.fetched = std::time(nullptr);
                save(body, job.latitude, job.longitude);
            }
        }
        {
            std::lock_guard lock(mutex_);
            answers_.push_back(std::move(answer));
        }
        signal();
    }
}

bool Weather::collect() {
    std::uint64_t count = 0;
    [[maybe_unused]] const auto got = read(event_, &count, sizeof count);
    std::deque<Answer> answers;
    {
        std::lock_guard lock(mutex_);
        answers.swap(answers_);
    }
    bool changed = false;
    for (Answer& answer : answers) {
        if (answer.search) {
            if (answer.name != searched_) continue;  // typing has moved on
            searching_ = false;
            found_ = std::move(answer.places);
            changed = true;
            continue;
        }
        asking_ = false;
        failed_ = !answer.ok;
        if (answer.ok) {
            report_ = std::move(answer.report);
            due_ = std::chrono::steady_clock::now() + refreshEvery;
        } else {
            due_ = std::chrono::steady_clock::now() + retryAfter;
        }
        std::fprintf(stderr, "weather: %s\n", answer.ok ? "updated" : "could not be fetched");
        changed = true;
    }
    return changed;
}

int Weather::timeout() const {
    if (!enabled_ || asking_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(due_ - std::chrono::steady_clock::now());
    return static_cast<int>(std::max<std::int64_t>(0, left.count()));
}

void Weather::update(double latitude, double longitude, bool enabled, bool now) {
    enabled_ = enabled;
    if (!enabled || asking_) return;
    const bool moved = std::abs(latitude - latitude_) > 1e-6 || std::abs(longitude - longitude_) > 1e-6;
    if (moved) {
        latitude_ = latitude;
        longitude_ = longitude;
        // A report from disk for this very place is still good until it is due.
        if (report_.valid && std::abs(report_.latitude - latitude) < 1e-6 && std::abs(report_.longitude - longitude) < 1e-6) {
            const std::time_t age = std::time(nullptr) - report_.fetched;
            const auto wait = refreshEvery - std::chrono::seconds(std::clamp<std::time_t>(age, 0, 3600));
            due_ = std::chrono::steady_clock::now() + std::max<std::chrono::steady_clock::duration>(wait, std::chrono::seconds(0));
            // A report kept by an older version lacks the hours and the later days: ask again at once.
            const bool older = report_.hours.empty() || report_.days.size() < 6;
            if (!now && !older && wait > std::chrono::seconds(0)) return;
        }
    } else if (!now && std::chrono::steady_clock::now() < due_) {
        // The monotonic clock stops while the machine sleeps: after waking, the wall clock tells.
        const bool stale = !failed_ && report_.valid && std::time(nullptr) - report_.fetched > 25 * 60;
        if (!stale) return;
    }
    asking_ = true;
    {
        std::lock_guard lock(mutex_);
        jobs_.push_back(Job{false, latitude, longitude, {}});
    }
    wake_.notify_one();
}

const Weather::Report* Weather::report() const {
    if (!report_.valid) return nullptr;
    if (std::abs(report_.latitude - latitude_) > 1e-6 || std::abs(report_.longitude - longitude_) > 1e-6) return nullptr;
    if (std::time(nullptr) - report_.fetched > keepFor) return nullptr;
    return &report_;
}

void Weather::search(const std::string& name) {
    if (name == searched_) return;
    searched_ = name;
    found_.clear();
    searching_ = !name.empty();
    if (name.empty()) return;
    {
        std::lock_guard lock(mutex_);
        std::erase_if(jobs_, [](const Job& job) { return job.search; });
        jobs_.push_back(Job{true, 0, 0, name});
    }
    wake_.notify_one();
}

std::string Weather::placeName(double latitude, double longitude) const {
    if (std::abs(latitude - placeLatitude_) > 1e-3 || std::abs(longitude - placeLongitude_) > 1e-3) return {};
    return place_;
}

void Weather::setPlaceName(const std::string& name, double latitude, double longitude) {
    place_ = name;
    placeLatitude_ = latitude;
    placeLongitude_ = longitude;
    const std::string file = std::filesystem::path(stateFile()).replace_filename("place.json").string();
    std::error_code error;
    if (name.empty()) {
        std::filesystem::remove(file, error);
        return;
    }
    std::filesystem::create_directories(std::filesystem::path(file).parent_path(), error);
    std::ofstream out(file, std::ios::trunc);
    out << Json{{"name", name}, {"latitude", latitude}, {"longitude", longitude}}.dump();
}

void Weather::save(const std::string& body, double latitude, double longitude) const {
    const std::string file = stateFile();
    std::error_code error;
    std::filesystem::create_directories(std::filesystem::path(file).parent_path(), error);
    // Written on the worker thread; only it writes the file.
    Json json = {{"latitude", latitude}, {"longitude", longitude}, {"fetched", std::time(nullptr)}, {"body", body}};
    const std::string temporary = file + ".tmp";
    {
        std::ofstream out(temporary, std::ios::trunc);
        if (!out) return;
        out << json.dump();
    }
    std::filesystem::rename(temporary, file, error);
}

void Weather::load() {
    {
        std::ifstream place(std::filesystem::path(stateFile()).replace_filename("place.json"));
        std::stringstream text;
        text << place.rdbuf();
        const Json json = Json::parse(text.str(), nullptr, false);
        if (!json.is_discarded() && json.is_object() && json.contains("name") && json.at("name").is_string()) {
            place_ = json.at("name").get<std::string>();
            placeLatitude_ = number(json, "latitude");
            placeLongitude_ = number(json, "longitude");
        }
    }
    std::ifstream in(stateFile());
    if (!in) return;
    std::stringstream text;
    text << in.rdbuf();
    const Json json = Json::parse(text.str(), nullptr, false);
    if (json.is_discarded() || !json.is_object() || !json.contains("body") || !json.at("body").is_string()) return;
    Report report;
    if (!parse(json.at("body").get<std::string>(), report)) return;
    report.latitude = number(json, "latitude");
    report.longitude = number(json, "longitude");
    report.fetched = static_cast<std::time_t>(number(json, "fetched"));
    report_ = std::move(report);
}

const char* Weather::glyph(int code, bool day) {
    switch (code) {
        case 0: return day ? "\U000F0599" : "\U000F0594";            // sunny, night
        case 1: case 2: return day ? "\U000F0595" : "\U000F0F31";    // partly cloudy
        case 3: return "\U000F0590";                                 // cloudy
        case 45: case 48: return "\U000F0591";                       // fog
        case 51: case 53: case 55: case 61: case 63: case 80: case 81: return "\U000F0597";  // rainy
        case 65: case 82: return "\U000F0596";                       // pouring
        case 56: case 57: case 66: case 67: return "\U000F067F";     // snow and rain
        case 71: case 73: case 75: case 77: case 85: case 86: return "\U000F0598";  // snowy
        case 95: return "\U000F067E";                                // lightning and rain
        case 96: case 99: return "\U000F0592";                       // hail
        default: return "\U000F0590";
    }
}

const char* Weather::words(int code) {
    switch (code) {
        case 0: return "Clear";
        case 1: return "Mostly clear";
        case 2: return "Partly cloudy";
        case 3: return "Cloudy";
        case 45: case 48: return "Fog";
        case 51: case 53: case 55: return "Drizzle";
        case 56: case 57: return "Freezing drizzle";
        case 61: return "Light rain";
        case 63: return "Rain";
        case 65: return "Heavy rain";
        case 66: case 67: return "Freezing rain";
        case 71: return "Light snow";
        case 73: return "Snow";
        case 75: return "Heavy snow";
        case 77: return "Snow grains";
        case 80: case 81: return "Showers";
        case 82: return "Heavy showers";
        case 85: case 86: return "Snow showers";
        case 95: return "Thunderstorm";
        case 96: case 99: return "Thunder and hail";
        default: return "Cloudy";
    }
}
