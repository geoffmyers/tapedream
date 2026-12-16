#include "fx/tapestop.h"

#include "dsp/math.h"

namespace td {

namespace {
constexpr int kGrid = 16;
constexpr float kMaxSeconds = 10.0f;
constexpr float kCrossfadeSeconds = 0.040f;
constexpr float kFadeSpeed = 0.03f;   // below this speed the level falls to silence
float powf_(float x, float p) { return x <= 0.0f ? 0.0f : fastExp2(p * fastLog2(x)); }
}  // namespace

void TapeStop::prepare(float sampleRate) {
    sr_ = sampleRate;
    for (DelayLine& d : line_) d.prepare(static_cast<int>(kMaxSeconds * sampleRate));
    maxDelay_ = 9.5f * sampleRate;
    reset();
}

void TapeStop::reset() {
    for (DelayLine& d : line_) d.clear();
    held_ = latched_ = false;
    active_ = crossfading_ = false;
    speed_ = prevSpeed_ = 1.0f;
    delay_ = 0.0f;
    xf_ = 0.0f;
    cellPos_ = 0;
}

void TapeStop::tick() {
    prevSpeed_ = speed_;
    cellPos_ = 0;
    if (crossfading_) {   // a press waits for the 40 ms crossfade onto the live signal, and is remembered
        if (held_) latched_ = true;
        return;
    }
    const bool held = held_ || latched_;
    latched_ = false;
    const float dt = static_cast<float>(kGrid) / sr_;
    if (held) {
        active_ = true;
        if (speed_ > 0.0f) {
            float tau = 1.0f - powf_(speed_, 0.625f);   // inverse of speed = (1 - tau)^1.6
            if (tau < 0.0f) tau = 0.0f;
            tau += dt / stopTime_;
            speed_ = tau >= 1.0f ? 0.0f : powf_(1.0f - tau, 1.6f);
        }
    } else if (active_ && speed_ < 1.0f) {
        float tau = powf_(speed_, 1.0f / 0.7f);         // inverse of speed = tau^0.7
        tau += dt / startTime_;
        if (tau >= 1.0f) {
            speed_ = 1.0f;
            if (delay_ > 0.0f) { crossfading_ = true; xf_ = 0.0f; }
            else active_ = false;
        } else {
            speed_ = powf_(tau, 0.7f);
        }
    }
}

void TapeStop::process(float* l, float* r, int n) {
    float* io[2] = {l, r};
    const float xfStep = 1.0f / (kCrossfadeSeconds * sr_);
    for (int i = 0; i < n; ++i) {
        const float in[2] = {io[0][i], io[1][i]};
        line_[0].write(in[0]);
        line_[1].write(in[1]);
        if (!active_) continue;   // bit-exact pass-through at rest

        float sp = speed_;
        if (!crossfading_) {
            if (cellPos_ < kGrid) ++cellPos_;
            sp = prevSpeed_ + (speed_ - prevSpeed_) * (static_cast<float>(cellPos_) * (1.0f / kGrid));
        }
        const float gain = sp >= kFadeSpeed ? 1.0f : sp / kFadeSpeed;
        for (int c = 0; c < 2; ++c) {
            const float d = delay_;
            const float s = d < 1.0f ? line_[c].readLinear(d) : line_[c].readHermite(d);
            float out = s * gain;
            if (crossfading_) out += xf_ * (in[c] - out);
            io[c][i] = out;
        }
        if (crossfading_) {
            xf_ += xfStep;
            if (xf_ >= 1.0f) { crossfading_ = false; active_ = false; delay_ = 0.0f; xf_ = 0.0f; }
        } else {
            delay_ += 1.0f - sp;
            if (delay_ > maxDelay_) delay_ = speed_ <= 0.0f ? 0.0f : maxDelay_;   // silent standstill: restart from live
        }
    }
}

}  // namespace td
