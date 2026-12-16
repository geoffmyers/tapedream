// Pulse: a tempo-synced, 16-step rhythmic gate on the voice sum, the "throbbing" of the synth.
//
// The gate is a pure function of the beat position, so any host that reports the position (or the
// engine's own free-running counter) lands every sample on the same gain whatever the block size.
// Step k (floor(beat / division)) is open when bit (k mod 16) of the pattern is set. Swing delays
// every even-numbered step (1-based) by swing * step / 2. Where a step differs from the one before
// it the gain follows a raised cosine of width smooth * step / 2 (never under 2 ms), starting at the
// step boundary. `depth` crossfades between the gated and the dry signal; switching the gate on or
// off and changing the depth ramp over 10 ms, and a pattern edit slews at 1 ms, so nothing clicks.
// pulse_cutoff exposes up to +4 octaves of filter cutoff to the voices while a step is open.
#pragma once
#include <cmath>
#include <cstdint>

#include "dsp/math.h"
#include "dsp/smoother.h"
#include "voice/lfo.h"

namespace td {

class PulseGate {
public:
    static constexpr float kMinRampSeconds = 0.002f;
    static constexpr float kMixSeconds = 0.01f;      // on/off and depth ramp
    static constexpr float kSlewSeconds = 0.001f;    // full-scale slew of the applied gain
    static constexpr float kCutoffOctaves = 4.0f;
    static constexpr int kGrid = 16;                 // update() is called once per control step

    void prepare(float sampleRate) {
        sr_ = sampleRate;
        mix_.setTime(kMixSeconds * 1000.0f, sampleRate);
        slew_ = 1.0f / (kSlewSeconds * sampleRate);
        onStep_ = static_cast<float>(kGrid) / (kMixSeconds * sampleRate);
        reset();
    }
    void reset() {
        mix_.snap(0.0f);
        mixTarget_ = 0.0f;
        onLevel_ = 0.0f;
        cutoffOct_ = 0.0f;
        snap_ = true;
        gain_ = 1.0f;
    }

    // Per control step; `rateIndex` is the pulse_rate enum value (0 = 4/1 ... 15 = 1/32).
    void setParams(bool on, int rateIndex, std::uint32_t pattern, float depth, float smooth, float swing, float cutoff01) {
        on_ = on;
        division_ = syncBeats(rateIndex + 1);
        pattern_ = pattern & 0xFFFFu;
        smooth_ = smooth;
        swing_ = swing;
        cutoff_ = cutoff01;
        const float target = on ? depth : 0.0f;
        if (target != mixTarget_) {
            mixTarget_ = target;
            mix_.setTarget(target);
        }
    }

    // Gate gain 0..1 at a beat position (a pure function of the parameters).
    float gateAt(double beat, double bpm) const {
        const double d = division_;
        const double s = static_cast<double>(swing_) * d * 0.5;
        const double u = std::floor(beat / d);
        std::int64_t k = static_cast<std::int64_t>(u);
        double start = u * d;
        if (k & 1) {
            if (beat < start + s) { k -= 1; start = static_cast<double>(k) * d; }   // still inside the lengthened even step
            else start += s;
        }
        double w = static_cast<double>(smooth_) * d * 0.5;
        const double minW = static_cast<double>(kMinRampSeconds) * bpm / 60.0;
        if (w < minW) w = minW;
        if (w > d * 0.5) w = d * 0.5;
        const float cur = bit(k), prev = bit(k - 1);
        const double t = (beat - start) / w;
        if (t >= 1.0 || cur == prev) return cur;
        const float c = 0.5f - 0.5f * fastCos2Pi(0.5f * static_cast<float>(t));   // raised cosine 0 -> 1
        return prev + (cur - prev) * c;
    }

    // Once per control step with the beat position at the END of the step: the cutoff offset the
    // voices interpolate towards, in octaves.
    void update(double beatEnd, double bpm) {
        const float target = on_ ? 1.0f : 0.0f;
        if (onLevel_ < target) { onLevel_ += onStep_; if (onLevel_ > target) onLevel_ = target; }
        else if (onLevel_ > target) { onLevel_ -= onStep_; if (onLevel_ < target) onLevel_ = target; }
        cutoffOct_ = onLevel_ > 0.0f ? cutoff_ * kCutoffOctaves * gateAt(beatEnd, bpm) * onLevel_ : 0.0f;
    }
    float cutoffModOct() const { return cutoffOct_; }

    // True while the gate changes the audio (on, or still ramping out after being switched off).
    bool active() const { return on_ || mix_.active() || mix_.current() != 0.0f; }

    // Gates `n` samples in place. `cellBeat0` is the beat position of the control cell's first sample and
    // `cellOffset` the index of the first of these samples within the cell: the position of sample i is
    // cellBeat0 + (cellOffset + i) * perSample, one multiplication, so it does not depend on where a host block boundary falls.
    void process(float* l, float* r, int n, double beatPos, double bpm) { process(l, r, n, beatPos, 0, bpm); }   // beatPos = the first sample's position
    void process(float* l, float* r, int n, double cellBeat0, int cellOffset, double bpm) {
        if (!active()) { snap_ = true; return; }
        const double perSample = bpm / (60.0 * static_cast<double>(sr_));
        for (int i = 0; i < n; ++i) {
            const float target = gateAt(cellBeat0 + perSample * static_cast<double>(cellOffset + i), bpm);
            if (snap_) { gain_ = target; snap_ = false; }
            else {
                const float dlt = target - gain_;
                gain_ += dlt > slew_ ? slew_ : (dlt < -slew_ ? -slew_ : dlt);
            }
            const float m = mix_.next();
            const float g = 1.0f - m + m * gain_;
            l[i] *= g;
            r[i] *= g;
        }
    }

private:
    float bit(std::int64_t k) const {
        const int i = static_cast<int>(((k % 16) + 16) % 16);
        return static_cast<float>((pattern_ >> i) & 1u);
    }

    float sr_ = 48000.0f;
    bool on_ = false;
    float division_ = 0.5f, smooth_ = 0.4f, swing_ = 0.0f, cutoff_ = 0.0f;
    std::uint32_t pattern_ = 0xFFFFu;
    LinearSmoother mix_;
    float mixTarget_ = 0.0f;
    float onLevel_ = 0.0f, onStep_ = 0.0f, cutoffOct_ = 0.0f;
    float slew_ = 1.0f, gain_ = 1.0f;
    bool snap_ = true;
};

}  // namespace td
