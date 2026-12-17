#pragma once

#include <array>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>

// What the machine is doing: processor, memory, graphics card and temperatures. It only samples
// while someone looks (`watch(true)`), so a closed control centre costs nothing. The processor and
// memory come from /proc, temperatures from hwmon, and the graphics card from nvidia-smi (run on a
// thread of its own, as it is slow) or from the amdgpu files.
struct SystemStats {
    static constexpr std::size_t history = 40;  // samples kept for the little graphs

    bool cpuKnown = false;
    float cpu = 0;        // 0 to 1
    int cpuTemp = -1;     // °C, -1 unknown
    bool memKnown = false;
    float mem = 0;        // 0 to 1
    double memUsed = 0, memTotal = 0;  // GiB
    bool gpuKnown = false;
    float gpu = 0;
    int gpuTemp = -1;
    float vram = 0;
    double vramUsed = 0, vramTotal = 0;  // GiB
    std::string gpuName;
    std::deque<float> cpuHistory, memHistory, gpuHistory;
};

class SystemMonitor {
public:
    SystemMonitor();
    ~SystemMonitor();
    SystemMonitor(const SystemMonitor&) = delete;
    SystemMonitor& operator=(const SystemMonitor&) = delete;

    // Starts or stops sampling. The graphs start afresh each time.
    void watch(bool on);
    bool watching() const { return watching_; }
    // Milliseconds until the next sample; -1 while nobody looks.
    int timeout() const;
    // Takes a sample when it is due. True if the numbers changed.
    bool update();
    const SystemStats& stats() const { return stats_; }

private:
    struct Gpu {
        bool known = false;
        float load = 0, vram = 0;
        double used = 0, total = 0;
        int temp = -1;
        std::string name;
    };
    void sampleCpu();
    void sampleMemory();
    void sampleTemperature();
    void sampleGpu();
    void gpuLoop();
    static Gpu readNvidia();
    static Gpu readAmd();

    SystemStats stats_;
    bool watching_ = false;
    std::chrono::steady_clock::time_point next_{};
    // Processor time at the last sample: busy and total jiffies.
    unsigned long long lastBusy_ = 0, lastTotal_ = 0;
    bool haveLast_ = false;
    std::string cpuTempFile_;   // found once
    bool cpuTempSearched_ = false;

    std::thread thread_;
    std::mutex mutex_;
    std::condition_variable wake_;
    bool quit_ = false;
    bool gpuWanted_ = false;
    Gpu gpu_;
};
