#pragma once

#include <poll.h>

#include <algorithm>
#include <chrono>
#include <functional>
#include <memory>
#include <span>
#include <vector>

// What the shell waits for. Each part of it signs up once for what it needs: descriptors to watch, when it wants to be
// woken, and turns in every round. A part may come and go: descriptors and waits are asked for anew each round.
//
// A round is: before(), sleep() until something happens, arrived() for what did, after(). Within each of them the parts
// have their turns in the order they signed up in.
class Loop {
public:
    struct Watch {
        int fd = -1;  // below zero: nothing to watch now
        short events = POLLIN;
    };
    using Turn = std::function<void()>;

    void watch(std::function<Watch()> what, Turn ready = {});
    // Milliseconds until this part wants its turns even if nothing happens; -1: it can wait for ever.
    void wait(std::function<int()> wait);
    void before(Turn turn) { before_.push_back(std::move(turn)); }
    void after(Turn turn) { after_.push_back(std::move(turn)); }

    // All that such a part has of fd(), events() and timeout(). It is there as long as the pointer has it, or always.
    template <typename Thing>
    void service(const std::unique_ptr<Thing>& thing, std::function<void(Thing&)> ready = {}) {
        add<Thing>([&thing] { return thing.get(); }, std::move(ready));
    }
    template <typename Thing>
    void part(Thing& thing, std::function<void(Thing&)> ready = {}) {
        add<Thing>([&thing] { return &thing; }, std::move(ready));
    }

    void runBefore();
    // Sleeps until something happens, also on these, whose `revents` are filled in. False, with errno, when it cannot.
    bool sleep(std::span<pollfd> own);
    void runArrived();
    void runAfter();

private:
    template <typename Thing, typename Find>
    void add(Find find, std::function<void(Thing&)> ready) {
        if constexpr (requires(Thing& t) { t.fd(); }) {
            watch(
                [find] {
                    Thing* thing = find();
                    if (!thing) return Watch{};
                    if constexpr (requires(Thing& t) { t.events(); }) return Watch{thing->fd(), thing->events()};
                    else return Watch{thing->fd()};
                },
                [find, ready = std::move(ready)] {
                    if (Thing* thing = find(); thing && ready) ready(*thing);
                });
        }
        if constexpr (requires(Thing& t) { t.timeout(); }) {
            wait([find] {
                Thing* thing = find();
                return thing ? thing->timeout() : -1;
            });
        }
    }

    struct Entry {
        std::function<Watch()> what;
        Turn ready;
    };
    std::vector<Entry> watches_;
    std::vector<std::function<int()>> waits_;
    std::vector<Turn> before_, after_;
    std::vector<pollfd> fds_;  // those of the round: the watches', then the caller's
};

// Milliseconds until then, for poll(): rounded up, and 0 when it is past.
inline int millisecondsUntil(std::chrono::steady_clock::time_point at) {
    const auto left = std::chrono::ceil<std::chrono::milliseconds>(at - std::chrono::steady_clock::now()).count();
    return static_cast<int>(std::clamp<std::chrono::milliseconds::rep>(left, 0, 24 * 3600 * 1000));
}
// The sooner of two waits, either of which may be -1 for never.
inline int sooner(int a, int b) { return a < 0 ? b : b < 0 ? a : std::min(a, b); }
