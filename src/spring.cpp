#include "spring.hpp"

#include <atomic>
#include <cmath>

namespace {
std::atomic<bool> instant{false};
}

void Spring::setInstant(bool on) { instant = on; }

// Uses the exact solution of the spring equation, so the result does not depend
// on the frame rate and cannot blow up after a long frame.
void Spring::step(float seconds) {
    if (resting() || seconds <= 0.0f) return;
    if (instant.load(std::memory_order_relaxed)) {
        value_ = target_;
        velocity_ = 0.0f;
        return;
    }

    const float omega = std::sqrt(style_.stiffness);
    const float zeta = style_.damping;
    const float x = value_ - target_;
    const float v = velocity_;

    if (zeta < 1.0f) {  // underdamped: overshoots and settles
        const float omegaD = omega * std::sqrt(1.0f - zeta * zeta);
        const float decay = std::exp(-zeta * omega * seconds);
        const float c = std::cos(omegaD * seconds);
        const float s = std::sin(omegaD * seconds);
        const float b = (v + zeta * omega * x) / omegaD;
        value_ = target_ + decay * (x * c + b * s);
        velocity_ = decay * ((b * omegaD - zeta * omega * x) * c -
                             (x * omegaD + zeta * omega * b) * s);
    } else {  // critically damped: no overshoot
        const float b = v + omega * x;
        const float decay = std::exp(-omega * seconds);
        value_ = target_ + decay * (x + b * seconds);
        velocity_ = decay * (v - omega * b * seconds);
    }

    // Close enough to be invisible: stop, so the shell can go back to sleep.
    if (std::abs(value_ - target_) < 0.001f && std::abs(velocity_) < 0.02f) {
        value_ = target_;
        velocity_ = 0.0f;
    }
}
