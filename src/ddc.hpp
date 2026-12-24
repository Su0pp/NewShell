#pragma once

#include <condition_variable>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// The brightness of monitors on a cable, over DDC/CI: the monitor's own setting, reached through
// the i2c lines of the graphics card (/dev/i2c-*). Talking to a monitor takes a tenth of a second or so,
// which is why a thread does it.
class Ddc {
public:
    struct Monitor {
        std::string connector;  // "DP-1"
        float level = 0;        // 0 to 1
    };

    Ddc();
    ~Ddc();
    Ddc(const Ddc&) = delete;
    Ddc& operator=(const Ddc&) = delete;

    int fd() const { return event_; }
    void acknowledge();
    // The monitors that answered.
    std::vector<Monitor> monitors() const;
    // Looks for monitors, or reads their brightness again (it can be changed with their own buttons).
    void look();
    // For one monitor, or for all of them with an empty name. Only the newest wish counts.
    void set(const std::string& connector, float level);

private:
    struct Line {
        int bus = -1;
        std::string connector;
        int most = 100;
        int now = 0;
    };
    void work();
    std::vector<Line> find(bool say);

    int event_ = -1;
    mutable std::mutex lock_;
    std::condition_variable wake_;
    std::vector<Monitor> monitors_;
    std::map<std::string, float> wishes_;
    bool look_ = true, stop_ = false;
    std::thread thread_;
};
