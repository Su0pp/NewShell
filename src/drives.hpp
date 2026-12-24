#pragma once

#include <systemd/sd-bus.h>

#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

// USB sticks, memory cards and other drives that come and go, through UDisks.
class Drives {
public:
    struct Volume {
        std::string id;     // the object path
        std::string name;   // its label, or the drive's name
        std::string mount;  // where it is mounted, or empty
        std::uint64_t size = 0;
        std::string drive;  // the object path of the drive it is on
        bool locked = false;  // encrypted, and not opened
        bool busy = false;    // being mounted or ejected
    };
    struct Event {
        enum class Kind { Arrived, Left, Open, Ejected, Failed } kind;
        std::string drive;   // object path
        std::string name;    // the drive's name
        std::string detail;  // Arrived: "64 GB · Label"; Open: the folder; Failed: why
        std::string volume;  // Arrived: the first of its volumes
    };

    static std::unique_ptr<Drives> connect();  // nullptr without a system bus
    ~Drives();
    Drives(const Drives&) = delete;
    Drives& operator=(const Drives&) = delete;

    int fd() const { return bus_ ? sd_bus_get_fd(bus_) : -1; }
    short events() const { return static_cast<short>(bus_ ? sd_bus_get_events(bus_) : 0); }
    int timeout() const;
    bool process();
    std::vector<Event> take() { return std::exchange(events_, {}); }

    const std::vector<Volume>& volumes() const { return volumes_; }
    // Mounts it if it is not mounted; an Open event says where. `quiet` only mounts.
    void open(const std::string& volume, bool quiet = false);
    // Unmounts everything on the drive and switches it off; Ejected says when it can be unplugged.
    void eject(const std::string& drive);

private:
    struct Drive {
        std::string name;
        bool usb = false, removable = false, optical = false, ejectable = false, canPowerOff = false;
    };
    struct Step {
        std::string path, interface, method;
    };
    struct Job {
        std::string drive, name;
        std::vector<Step> steps;  // the next one last
        std::string doing;
    };
    struct Call {
        Drives* owner;
        std::string id;
        bool quiet;
    };

    Drives() = default;
    void soon(std::chrono::milliseconds wait);
    void fetch();
    void next(const std::string& drive);
    std::string nameOf(const std::string& drive) const;

    static int onSignal(sd_bus_message* signal, void* data, sd_bus_error*);
    static int onObjects(sd_bus_message* reply, void* data, sd_bus_error*);
    static int onMounted(sd_bus_message* reply, void* data, sd_bus_error*);
    static int onStep(sd_bus_message* reply, void* data, sd_bus_error*);

    sd_bus* bus_ = nullptr;
    std::map<std::string, Drive> drives_;
    std::vector<Volume> volumes_;
    std::map<std::string, std::string> opened_;  // an encrypted volume -> the block it became
    std::set<std::string> known_;     // drives with a volume, already told about
    std::map<std::string, std::string> names_;
    std::set<std::string> mounting_;
    std::map<std::string, Job> jobs_;
    std::vector<Event> events_;
    bool first_ = true, wanted_ = false, changed_ = false;
    std::chrono::steady_clock::time_point fetchAt_{};
};

// "64 GB"
std::string driveSize(std::uint64_t bytes);
