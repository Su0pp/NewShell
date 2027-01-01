#include "greetd.hpp"

#include <fcntl.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#include <cerrno>
#include <cstdint>
#include <cstring>

namespace greeter {

Connection::~Connection() {
    if (fd_ >= 0) close(fd_);
}

bool Connection::open(const std::string& path) {
    sockaddr_un to{};
    to.sun_family = AF_UNIX;
    if (path.empty() || path.size() >= sizeof to.sun_path) return false;
    std::memcpy(to.sun_path, path.c_str(), path.size() + 1);
    fd_ = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0);
    if (fd_ >= 0 && connect(fd_, reinterpret_cast<const sockaddr*>(&to), sizeof to) == 0) {
        fcntl(fd_, F_SETFL, fcntl(fd_, F_GETFL) | O_NONBLOCK);
        return true;
    }
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
    return false;
}

bool Connection::send(const std::string& json) {
    if (fd_ < 0) return false;
    const auto length = static_cast<std::uint32_t>(json.size());
    std::string message(reinterpret_cast<const char*>(&length), sizeof length);
    message.reserve(sizeof length + json.size());
    message += json;
    // A few hundred bytes to a reader that waits for them: they always fit.
    const ssize_t sent = ::send(fd_, message.data(), message.size(), MSG_NOSIGNAL);
    const bool whole = sent == static_cast<ssize_t>(message.size());
    explicit_bzero(message.data(), message.size());
    return whole;
}

std::vector<std::string> Connection::receive() {
    std::vector<std::string> out;
    if (fd_ < 0) return out;
    char buffer[4096];
    for (;;) {
        const ssize_t n = read(fd_, buffer, sizeof buffer);
        if (n > 0) {
            read_.append(buffer, static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && errno == EINTR) continue;
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) break;
        close(fd_);
        fd_ = -1;
        break;
    }
    std::uint32_t length = 0;
    while (read_.size() >= sizeof length) {
        std::memcpy(&length, read_.data(), sizeof length);
        if (length > (1U << 20)) {
            read_.clear();
            break;
        }
        if (read_.size() < sizeof length + length) break;
        out.push_back(read_.substr(sizeof length, length));
        read_.erase(0, sizeof length + length);
    }
    return out;
}

}  // namespace greeter

