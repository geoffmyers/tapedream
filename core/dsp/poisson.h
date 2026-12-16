// Poisson event arrivals by time rescaling: unit-rate exponential gaps are drawn from a stream
// (-ln u via fastLog2, no libm) and consumed as rate * dt, so a rate that changes while waiting
// is honoured exactly and the draw sequence does not depend on the rate history.
#pragma once
#include "dsp/math.h"
#include "dsp/rng.h"

namespace td {

class PoissonTimer {
public:
    // Fresh state; the first gap is drawn on the first advance().
    void reset() { acc_ = 0.0f; gap_ = -1.0f; }
    // Advances by `rate * dt` (events per unit time times elapsed time). Returns true when an
    // event fires; the next gap is drawn immediately.
    bool advance(float rateTimesDt, RandomStream& rs) {
        if (gap_ < 0.0f) gap_ = nextGap(rs);
        acc_ += rateTimesDt;
        if (acc_ < gap_) return false;
        acc_ = 0.0f;
        gap_ = nextGap(rs);
        return true;
    }
private:
    static float nextGap(RandomStream& rs) {
        const float u = 1.0f - rs.nextUniform();   // (0, 1]
        return -0.693147181f * fastLog2(u);
    }
    float acc_ = 0.0f, gap_ = -1.0f;
};

}  // namespace td
