#pragma once

#include <string>
#include <vector>

namespace greeter {

// greetd's socket. Messages are a length and JSON; one is answered before the next is sent.
class Connection {
public:
    ~Connection();
    // False when it cannot be reached.
    bool open(const std::string& path);
    int fd() const { return fd_; }
    bool send(const std::string& json);
    // What has come, whole messages only. Nothing left to come: closed() is true.
    std::vector<std::string> receive();
    bool closed() const { return fd_ < 0; }

private:
    int fd_ = -1;
    std::string read_;
};

}  // namespace greeter
