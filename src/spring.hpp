#pragma once

#include "theme.hpp"

// A value that follows its target like a damped spring. Changing the target
// mid-flight keeps the current velocity, so interrupted motion stays smooth.
class Spring {
public:
    explicit Spring(theme::SpringStyle style, float value = 0.0f)
        : style_(style), value_(value), target_(value) {}

    void setTarget(float target) { target_ = target; }
    // Moves there at once, without motion of its own; it then heads for the target.
    void jump(float value) {
        value_ = value;
        velocity_ = 0.0f;
    }
    // Adds velocity, in value units per second.
    void kick(float velocity) { velocity_ += velocity; }
    void step(float seconds);
    // With this on, every spring is at its target after its next step: no motion at all.
    static void setInstant(bool on);

    float value() const { return value_; }
    float target() const { return target_; }
    bool resting() const { return value_ == target_ && velocity_ == 0.0f; }

private:
    theme::SpringStyle style_;
    float value_;
    float target_;
    float velocity_ = 0.0f;
};
