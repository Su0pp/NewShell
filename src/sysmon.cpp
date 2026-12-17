#include "sysmon.hpp"

#include <fcntl.h>
#include <signal.h>
#include <sys/select.h>
#include <sys/wait.h>
#include <unistd.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

namespace {

constexpr auto interval = 1000ms;
constexpr auto gpuInterval = 2s;

// NEWSHELL_SYSROOT stands in for "/" in tests: it holds proc/ and sys/.
std::string rooted(const std::string& path) {
    const char* root = std::getenv("NEWSHELL_SYSROOT");
    return root ? std::string(root) + path : path;
}

void push(std::deque<float>& list, float value) {
    list.push_back(value);
    while (list.size() > SystemStats::history) list.pop_front();
}

bool readNumber(const std::string& path, double& value) {
    std::ifstream file(path);
    return static_cast<bool>(file >> value);
}

std::string readWord(const std::string& path) {
    std::ifstream file(path);
    std::string word;
    file >> word;
    return word;
}

// The first line of a program's output, or empty. No shell is involved, and a program that does
// not exist, or does not answer, gives nothing.
std::string firstLine(const char* program, const std::vector<std::string>& arguments) {
    int fds[2];
    if (pipe(fds) != 0) return {};
    const pid_t child = fork();
    if (child < 0) {
        close(fds[0]);
        close(fds[1]);
        return {};
    }
    if (child == 0) {
        dup2(fds[1], 1);
        const int null = open("/dev/null", O_WRONLY);
        if (null >= 0) dup2(null, 2);
        close(fds[0]);
        close(fds[1]);
        std::vector<char*> argv{const_cast<char*>(program)};
        for (const std::string& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
        argv.push_back(nullptr);
        execvp(program, argv.data());
        _exit(127);
    }
    close(fds[1]);
    std::string out;
    char buffer[512];
    // nvidia-smi answers in well under a second; a stuck one is given up on.
    for (int waited = 0; waited < 40; ++waited) {
        fd_set set;
        FD_ZERO(&set);
        FD_SET(fds[0], &set);
        timeval wait{0, 100'000};
        const int ready = select(fds[0] + 1, &set, nullptr, nullptr, &wait);
        if (ready > 0) {
            const ssize_t n = read(fds[0], buffer, sizeof buffer);
            if (n <= 0) break;
            out.append(buffer, static_cast<std::size_t>(n));
            if (out.size() > 4096) break;
        }
    }
    close(fds[0]);
    kill(child, SIGKILL);
    waitpid(child, nullptr, 0);
    const auto end = out.find('\n');
    return end == std::string::npos ? out : out.substr(0, end);
}

}  // namespace

SystemMonitor::SystemMonitor() = default;

SystemMonitor::~SystemMonitor() {
    {
        std::lock_guard lock(mutex_);
        quit_ = true;
    }
    wake_.notify_all();
    if (thread_.joinable()) thread_.join();
}

void SystemMonitor::watch(bool on) {
    if (on == watching_) return;
    watching_ = on;
    {
        std::lock_guard lock(mutex_);
        gpuWanted_ = on;
    }
    if (on) {
        stats_ = {};
        haveLast_ = false;
        next_ = std::chrono::steady_clock::now();
        if (!thread_.joinable()) thread_ = std::thread([this] { gpuLoop(); });
        wake_.notify_all();
        update();  // the first sample (the processor needs a second to say anything)
    }
}

int SystemMonitor::timeout() const {
    if (!watching_) return -1;
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(next_ - std::chrono::steady_clock::now());
    return std::max(0, static_cast<int>(left.count()));
}

bool SystemMonitor::update() {
    if (!watching_ || std::chrono::steady_clock::now() < next_) return false;
    next_ = std::chrono::steady_clock::now() + interval;
    sampleCpu();
    sampleMemory();
    sampleTemperature();
    sampleGpu();
    return true;
}

void SystemMonitor::sampleCpu() {
    std::ifstream file(rooted("/proc/stat"));
    std::string label;
    unsigned long long user = 0, nice = 0, system = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
    if (!(file >> label >> user >> nice >> system >> idle >> iowait >> irq >> softirq >> steal) || label != "cpu") return;
    const unsigned long long idleAll = idle + iowait;
    const unsigned long long busy = user + nice + system + irq + softirq + steal;
    const unsigned long long total = busy + idleAll;
    if (haveLast_ && total > lastTotal_) {
        stats_.cpuKnown = true;
        stats_.cpu = std::clamp(static_cast<float>(busy - lastBusy_) / static_cast<float>(total - lastTotal_), 0.0f, 1.0f);
        push(stats_.cpuHistory, stats_.cpu);
    }
    lastBusy_ = busy;
    lastTotal_ = total;
    haveLast_ = true;
}

void SystemMonitor::sampleMemory() {
    std::ifstream file(rooted("/proc/meminfo"));
    std::string key, unit;
    double value = 0, total = 0, available = -1;
    while (file >> key >> value) {
        std::getline(file, unit);
        if (key == "MemTotal:") total = value;
        if (key == "MemAvailable:") available = value;
    }
    if (total <= 0 || available < 0) return;
    stats_.memKnown = true;
    stats_.memTotal = total / (1024.0 * 1024.0);
    stats_.memUsed = (total - available) / (1024.0 * 1024.0);
    stats_.mem = std::clamp(static_cast<float>((total - available) / total), 0.0f, 1.0f);
    push(stats_.memHistory, stats_.mem);
}

void SystemMonitor::sampleTemperature() {
    if (!cpuTempSearched_) {
        cpuTempSearched_ = true;
        std::error_code error;
        // The processor's own sensor by name; the first match in this order wins.
        for (const char* wanted : {"coretemp", "k10temp", "zenpower", "cpu_thermal", "x86_pkg_temp"}) {
            for (const auto& entry : fs::directory_iterator(rooted("/sys/class/hwmon"), error)) {
                if (readWord((entry.path() / "name").string()) != wanted) continue;
                double probe = 0;
                // temp1 is the package (Intel) or Tctl (AMD).
                if (readNumber((entry.path() / "temp1_input").string(), probe)) {
                    cpuTempFile_ = (entry.path() / "temp1_input").string();
                    break;
                }
            }
            if (!cpuTempFile_.empty()) break;
        }
        if (cpuTempFile_.empty()) {
            for (const auto& entry : fs::directory_iterator(rooted("/sys/class/thermal"), error)) {
                if (readWord((entry.path() / "type").string()) != "x86_pkg_temp") continue;
                cpuTempFile_ = (entry.path() / "temp").string();
                break;
            }
        }
    }
    double milli = 0;
    stats_.cpuTemp = !cpuTempFile_.empty() && readNumber(cpuTempFile_, milli)
                         ? static_cast<int>(std::lround(milli / 1000.0)) : -1;
}

SystemMonitor::Gpu SystemMonitor::readNvidia() {
    Gpu gpu;
    const std::string line = firstLine("nvidia-smi", {"--query-gpu=name,utilization.gpu,memory.used,memory.total,temperature.gpu",
                                                      "--format=csv,noheader,nounits"});
    if (line.empty()) return gpu;
    std::vector<std::string> parts;
    std::stringstream stream(line);
    for (std::string part; std::getline(stream, part, ',');) {
        const auto first = part.find_first_not_of(' ');
        parts.push_back(first == std::string::npos ? "" : part.substr(first));
    }
    if (parts.size() < 5) return gpu;
    char* end = nullptr;
    const double load = std::strtod(parts[1].c_str(), &end);
    if (end == parts[1].c_str()) return gpu;  // "[N/A]" or an error text
    const double used = std::strtod(parts[2].c_str(), nullptr);
    const double total = std::strtod(parts[3].c_str(), nullptr);
    gpu.known = true;
    gpu.name = parts[0];
    gpu.load = std::clamp(static_cast<float>(load / 100.0), 0.0f, 1.0f);
    gpu.used = used / 1024.0;
    gpu.total = total / 1024.0;
    gpu.vram = total > 0 ? std::clamp(static_cast<float>(used / total), 0.0f, 1.0f) : 0.0f;
    gpu.temp = static_cast<int>(std::lround(std::strtod(parts[4].c_str(), nullptr)));
    return gpu;
}

SystemMonitor::Gpu SystemMonitor::readAmd() {
    Gpu gpu;
    std::error_code error;
    for (const auto& card : fs::directory_iterator(rooted("/sys/class/drm"), error)) {
        const fs::path device = card.path() / "device";
        double load = 0;
        if (!readNumber((device / "gpu_busy_percent").string(), load)) continue;
        gpu.known = true;
        gpu.load = std::clamp(static_cast<float>(load / 100.0), 0.0f, 1.0f);
        gpu.name = "AMD GPU";
        double used = 0, total = 0;
        if (readNumber((device / "mem_info_vram_used").string(), used) &&
            readNumber((device / "mem_info_vram_total").string(), total) && total > 0) {
            gpu.used = used / (1024.0 * 1024 * 1024);
            gpu.total = total / (1024.0 * 1024 * 1024);
            gpu.vram = std::clamp(static_cast<float>(used / total), 0.0f, 1.0f);
        }
        for (const auto& hw : fs::directory_iterator(device / "hwmon", error)) {
            double milli = 0;
            if (readNumber((hw.path() / "temp1_input").string(), milli)) gpu.temp = static_cast<int>(std::lround(milli / 1000.0));
        }
        break;
    }
    return gpu;
}

// Samples the graphics card while the monitor is watched. nvidia-smi starts a process and takes
// a moment, so it runs here and the main thread only picks up the latest answer.
void SystemMonitor::gpuLoop() {
    bool nvidiaMissing = false;
    for (;;) {
        {
            std::unique_lock lock(mutex_);
            wake_.wait(lock, [&] { return quit_ || gpuWanted_; });
            if (quit_) return;
        }
        Gpu gpu = nvidiaMissing ? Gpu{} : readNvidia();
        if (!gpu.known) {
            nvidiaMissing = true;  // no nvidia-smi, or no card it can read: look at the amdgpu files
            gpu = readAmd();
        }
        {
            std::unique_lock lock(mutex_);
            gpu_ = gpu;
            if (quit_) return;
            wake_.wait_for(lock, gpuInterval, [&] { return quit_ || !gpuWanted_; });
            if (quit_) return;
        }
    }
}

void SystemMonitor::sampleGpu() {
    Gpu gpu;
    {
        std::lock_guard lock(mutex_);
        gpu = gpu_;
    }
    stats_.gpuKnown = gpu.known;
    if (!gpu.known) return;
    stats_.gpu = gpu.load;
    stats_.gpuTemp = gpu.temp;
    stats_.vram = gpu.vram;
    stats_.vramUsed = gpu.used;
    stats_.vramTotal = gpu.total;
    stats_.gpuName = gpu.name;
    push(stats_.gpuHistory, gpu.load);
}
