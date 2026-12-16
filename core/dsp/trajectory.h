// Random trajectories that can be re-keyed while they are audible, without a step.
//
// A random process (a wow walk, a drift, an echo wander) is a pure function of (variation, song
// position of its last re-key). When it is re-keyed while sound is passing through it, the old
// trajectory keeps running and the new one fades in over exactly kFadeSeconds (smoothstep, exactly 0 at the start and exactly 1 at
// the end): the output is the nested blend lerp(lerp(old0, old1, a1), new, a2) of what each
// trajectory produces. Nothing steps (every trajectory is continuous and the ramps start at 0), and
// once the newest ramp reaches 1 everything older is dropped, so the state is then exactly the pure
// (variation, position) trajectory. A third re-key inside a fade is blended in the same way; a fourth
// drops the oldest (a small step, only for re-keys less than 2 s apart).
#pragma once

namespace td {

inline constexpr float kRekeyFadeSeconds = 2.0f;

template <class State, int N = 3>
class Trajectories {
public:
    void setFadeSamples(long n) { len_ = n < 1 ? 1 : n; }
    int count() const { return count_; }
    State& at(int i) { return s_[i]; }
    const State& at(int i) const { return s_[i]; }
    State& newest() { return s_[count_ - 1]; }
    const State& newest() const { return s_[count_ - 1]; }

    // Drops every older trajectory (a fresh start).
    void collapse() { if (count_ > 1) { s_[0] = s_[count_ - 1]; } count_ = 1; }

    // Adds a trajectory (default state to be keyed by the caller) that fades in from 0.
    State& begin() {
        if (count_ == N) {   // full: the oldest goes
            for (int i = 0; i + 1 < N; ++i) { s_[i] = s_[i + 1]; pos_[i] = pos_[i + 1]; }
            --count_;
        }
        pos_[count_] = 0;
        return s_[count_++];
    }

    // One sample passes: every ramp moves on; an older trajectory is dropped once the next one is at 1.
    void advance() {
        if (count_ == 1) return;
        for (int i = 1; i < count_; ++i) if (pos_[i] < len_) ++pos_[i];
        int top = 0;   // the newest trajectory whose ramp has completed
        for (int i = 1; i < count_; ++i) if (pos_[i] >= len_) top = i;
        if (top > 0) {
            for (int i = top; i < count_; ++i) { s_[i - top] = s_[i]; pos_[i - top] = pos_[i]; }
            count_ -= top;
        }
    }

    // Ramp of trajectory i (i >= 1): exactly 0 at its start, exactly 1 at the end, smoothstep in between. A
    // straight line would start with a slope, and the slope times the difference between the trajectories'
    // read offsets (hundreds of samples at full wow) is a step in the tape speed (up to ~10 cents); the
    // smoothstep starts and ends with zero slope, so the speed changes smoothly.
    float ramp(int i) const {
        if (pos_[i] >= len_) return 1.0f;
        const float t = static_cast<float>(pos_[i]) / static_cast<float>(len_);
        return t * t * (3.0f - 2.0f * t);
    }

private:
    State s_[N];
    long pos_[N] = {};
    long len_ = 96000;
    int count_ = 1;
};

}  // namespace td
