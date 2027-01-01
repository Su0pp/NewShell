#include "image.hpp"

#include <atomic>
#include <mutex>

namespace {

constexpr std::size_t deadKept = 1024;

std::mutex deadLock;
std::uint64_t deadNext = 0;        // the number the next one gets
std::vector<std::uint64_t> dead;   // the most recent ones; dead[i] has number deadNext - dead.size() + i

}  // namespace

std::uint64_t newImageId() {
    static std::atomic<std::uint64_t> next = 1;
    return next++;
}

std::uint64_t newBufferId() {
    static std::atomic<std::uint64_t> next = 1;
    return next++ + (std::uint64_t{1} << 62);
}

void buryBuffer(std::uint64_t id) {
    const std::lock_guard guard(deadLock);
    dead.push_back(id);
    ++deadNext;
    if (dead.size() > deadKept) dead.erase(dead.begin(), dead.begin() + static_cast<std::ptrdiff_t>(dead.size() - deadKept));
}

std::vector<std::uint64_t> deadBuffersSince(std::uint64_t& since) {
    const std::lock_guard guard(deadLock);
    const std::uint64_t first = deadNext - dead.size();
    if (since < first) since = first;
    std::vector<std::uint64_t> out(dead.begin() + static_cast<std::ptrdiff_t>(since - first), dead.end());
    since = deadNext;
    return out;
}
