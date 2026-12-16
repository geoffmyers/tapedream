// Tape stop: the whole mix is read back from a 10 s delay line at a playback speed that falls to 0
// while the stop is held and rises again on release, so pitch and level slide down like a deck
// whose motor is switched off.
//   stopping:  speed = (1 - t/T)^1.6, T = tape_stop_time; held at 0 (output silent) while still held
//   starting:  speed = (t/T)^0.7,     T = tape_start_time
// The read delay is the integral of (1 - speed): the tape falls behind the live signal while it
// slows. When the speed is back at 1 the read position crossfades (40 ms) onto the live signal, so
// there is no latency afterwards. At rest the stage is a bit-exact pass-through. A press during
// the 40 ms crossfade is latched and takes effect when it finishes. The speed advances on the 16-sample grid (tick) and is
// interpolated linearly across each cell.
#pragma once
#include "dsp/delay.h"

namespace td {

class TapeStop {
public:
    static constexpr int kGrid = 16;   // tick() runs once per engine control step (checked against Engine::kGrid)
    void prepare(float sampleRate);   // allocates the 10 s delay lines
    void reset();
    void setHeld(bool held) { held_ = held; }
    void setTimes(float stopSeconds, float startSeconds) { stopTime_ = stopSeconds; startTime_ = startSeconds; }
    void tick();                      // grid tick: advances the speed by 16 samples
    void process(float* l, float* r, int n);

    float speed() const { return speed_; }   // playback speed ratio, 1 at rest, 0 when stopped
    bool active() const { return active_; }

private:
    float sr_ = 48000.0f;
    bool held_ = false, latched_ = false, active_ = false, crossfading_ = false;
    float stopTime_ = 1.2f, startTime_ = 0.6f;
    float speed_ = 1.0f, prevSpeed_ = 1.0f;
    float delay_ = 0.0f, maxDelay_ = 0.0f, xf_ = 0.0f;
    int cellPos_ = 0;
    DelayLine line_[2];
};

}  // namespace td
