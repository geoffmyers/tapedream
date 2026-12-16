// Linear parameter smoother: reaches its target in exactly round(ms * sr / 1000) samples.
#pragma once
#include <cmath>

namespace td {

class LinearSmoother {
public:
    void setTime(float ms, float sampleRate) {
        steps_ = static_cast<int>(std::floor(ms * 0.001f * sampleRate + 0.5f));
        if (steps_ < 0) steps_ = 0;
    }
    void setTarget(float t) {
        target_ = t;
        if (steps_ <= 0) { current_ = t; remaining_ = 0; return; }
        remaining_ = steps_;
        step_ = (t - current_) / static_cast<float>(steps_);
    }
    float next() {
        if (remaining_ > 0) {
            if (--remaining_ == 0) current_ = target_;
            else current_ += step_;
        }
        return current_;
    }
    bool active() const { return remaining_ > 0; }
    void snap(float v) { current_ = target_ = v; remaining_ = 0; }
    float current() const { return current_; }
    float target() const { return target_; }

private:
    float current_ = 0.0f, target_ = 0.0f, step_ = 0.0f;
    int steps_ = 0, remaining_ = 0;
};

}  // namespace td
