#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <ctime>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "ical.hpp"
#include "when.hpp"

// The events of every calendar: the shell's own one, a file at ~/.local/share/newshell/calendar.ics that events are
// added to, and those subscribed to by an address (https or webcal) or kept in files (one .ics, or a folder of them
// as vdirsyncer makes). A worker thread fetches and reads them; subscriptions are kept on disk for when there is no
// network.
class Agenda {
public:
    struct Source {
        std::string address;  // "" for the own calendar; an https address may hold a secret, so it is not shown whole
        std::string name;
        int events = 0;
        bool loaded = false;   // there is something to show
        std::string problem;   // what went wrong at the last try, or ""
    };
    struct Entry {
        std::string title, place, calendar, uid;
        std::time_t start = 0, end = 0;
        bool allDay = false, own = false, repeats = false;
        int source = 0;  // its number among sources(), for the colour
        std::vector<int> alarms;  // seconds before the start
    };

    Agenda();
    ~Agenda();
    Agenda(const Agenda&) = delete;
    Agenda& operator=(const Agenda&) = delete;

    // Becomes readable when a calendar has come in; collect() takes it. True if anything changed.
    int fd() const { return event_; }
    bool collect();
    // Has what is due fetched and files that changed read. With `now` those are looked at at once.
    void update(bool now = false);
    int timeout() const;

    const std::vector<Source>& sources() const { return shown_; }
    // What is on between two moments: whole days first, then by time.
    std::vector<Entry> between(std::time_t from, std::time_t to) const;
    std::vector<Entry> onDay(std::chrono::sys_days day) const;
    // The sources with something on each of the 42 days from this one, at most three each.
    const std::vector<std::vector<int>>& marks(std::chrono::sys_days first) const;
    // Goes up with every change.
    std::uint64_t revision() const { return revision_; }

    // Subscribes to an address, a file or a folder. "" or what is wrong with it.
    std::string subscribe(const std::string& address);
    void unsubscribe(const std::string& address);
    // The own calendar. False when the file could not be written.
    bool add(const PlannedEvent& event);
    bool remove(const std::string& uid);
    // Reads the list of calendars again (a backup was restored).
    void reload();

    // The reminders that are due; each comes once. `usual` is how many minutes before events that do not say; 0
    // switches all of them off.
    struct Reminder {
        Entry entry;
        std::int64_t left = 0;  // seconds until it starts
    };
    std::vector<Reminder> takeReminders(int usual);

private:
    struct Calendar {
        Source source;
        std::shared_ptr<const ical::Calendar> data;
        std::time_t due = 0;
        bool asked = false;
        std::string signature;  // of files: names, sizes and times
    };
    struct Job {
        std::string address, signature;
        bool cached = false;  // what was kept on disk is shown first
    };
    struct Answer {
        std::string address, signature, problem;
        std::shared_ptr<const ical::Calendar> data;
        bool unchanged = false, cached = false;
    };
    void work();
    Answer look(const Job& job);
    void ask(Calendar& calendar, bool cached = false);
    void load();
    void save() const;
    void changed();
    void readOwn();
    void plan(int usual);

    int event_ = -1;
    std::vector<Calendar> calendars_;  // the own one first
    std::vector<Source> shown_;
    std::uint64_t revision_ = 1;
    mutable std::uint64_t markedFor_ = 0;
    mutable std::chrono::sys_days marked_{};
    mutable std::vector<std::vector<int>> marks_;

    struct Due {
        std::time_t at;
        std::string key;
        Entry entry;
    };
    std::vector<Due> due_;  // the next day's, in order
    std::time_t plannedAt_ = 0;
    std::uint64_t plannedFor_ = 0;
    int usual_ = -1;
    std::map<std::string, std::time_t> reminded_;  // and when the event starts
    std::chrono::steady_clock::time_point looked_{};

    std::mutex mutex_;
    std::condition_variable wake_;
    std::deque<Job> jobs_;
    std::deque<Answer> answers_;
    bool stopping_ = false;
    std::atomic<bool> abort_ = false;
    std::thread thread_;
};
