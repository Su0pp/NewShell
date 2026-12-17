#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// The weather where the night mode's location is, from Open-Meteo (no account or key). A worker
// thread does the asking, so a slow network never stalls the shell. The last answer is kept on
// disk, so the weather shows at once after a restart and while offline, for a few hours.
class Weather {
public:
    struct Day {
        std::time_t date = 0;  // local midnight
        int code = 0;          // WMO weather code
        double high = 0, low = 0;
        int rain = 0;  // the chance of rain, in percent
    };
    struct Hour {
        std::time_t time = 0;
        double temperature = 0;
        int code = 0;
        int rain = 0;
        bool day = true;
    };
    struct Report {
        bool valid = false;
        double latitude = 0, longitude = 0;
        double temperature = 0, feels = 0;  // Celsius
        int code = 0;
        bool day = true;
        double wind = 0;  // km/h
        std::vector<Day> days;  // today first
        std::vector<Hour> hours;  // every hour of those days
        std::time_t fetched = 0;
    };
    // A place found by name.
    struct Place {
        std::string name, region, country;
        double latitude = 0, longitude = 0;
    };

    Weather();
    ~Weather();
    Weather(const Weather&) = delete;
    Weather& operator=(const Weather&) = delete;

    // Becomes readable when an answer has come in; collect() takes it. True if anything changed.
    int fd() const { return event_; }
    bool collect();
    // Milliseconds until the next refresh is due (or -1 when switched off).
    int timeout() const;
    // Asks again when a refresh is due, the place has moved or `now` is true. Cheap otherwise.
    void update(double latitude, double longitude, bool enabled, bool now = false);

    // The report, if there is one for this place that is less than three hours old.
    const Report* report() const;
    // True after the last try to ask failed (the report, if any, is older).
    bool failed() const { return failed_; }

    // Looking a place up by name, for `:location`. Answers come through fd() too.
    void search(const std::string& name);
    const std::string& searched() const { return searched_; }
    const std::vector<Place>& found() const { return found_; }
    bool searching() const { return searching_; }

    // The name a place was picked by (from search()), kept on disk; empty when the location was
    // typed as numbers or has changed since.
    std::string placeName(double latitude, double longitude) const;
    void setPlaceName(const std::string& name, double latitude, double longitude);

    // The picture and the words for a WMO code.
    static const char* glyph(int code, bool day);
    static const char* words(int code);

private:
    struct Job {
        bool search = false;
        double latitude = 0, longitude = 0;
        std::string name;
    };
    struct Answer {
        bool search = false;
        bool ok = false;
        Report report;
        std::string name;
        std::vector<Place> places;
    };
    void work();
    void signal();
    void save(const std::string& body, double latitude, double longitude) const;
    void load();

    int event_ = -1;
    Report report_;
    bool failed_ = false;
    bool enabled_ = false;
    bool asking_ = false;
    double latitude_ = 1000, longitude_ = 1000;  // the place asked about last
    std::chrono::steady_clock::time_point due_{};
    std::string place_;
    double placeLatitude_ = 1000, placeLongitude_ = 1000;
    std::string searched_;
    std::vector<Place> found_;
    bool searching_ = false;

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Answer> answers_;
    bool stopping_ = false;
    std::atomic<bool> abort_ = false;
    std::thread thread_;
};
