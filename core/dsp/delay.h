// Circular delay line. Capacity is rounded up to a power of two (mask-based wrap).
// Delay convention: after write(x), a delay of 0 reads x, a delay of d reads the sample
// written d writes ago.
#pragma once
#include <cmath>
#include <vector>

namespace td {

class DelayLine {
public:
    // Allocates; call outside the audio thread. Supports delays up to maxSamples.
    void prepare(int maxSamples) {
        int cap = 8;
        while (cap < maxSamples + 4) cap <<= 1;               // + margin for Hermite taps
        buf_.assign(static_cast<size_t>(cap), 0.0f);
        mask_ = cap - 1;
        maxDelay_ = static_cast<float>(cap - 3);
        pos_ = 0;
    }
    void clear() { for (float& v : buf_) v = 0.0f; pos_ = 0; }
    void write(float x) { pos_ = (pos_ + 1) & mask_; buf_[static_cast<size_t>(pos_)] = x; }
    int capacity() const { return mask_ + 1; }

    float readLinear(float d) const {
        d = clampDelay(d, 0.0f);
        const int i = static_cast<int>(std::floor(d));
        const float f = d - static_cast<float>(i);
        const float a = at(i), b = at(i + 1);
        return a + f * (b - a);
    }
    // 4-point, 3rd-order Hermite. Needs a neighbour newer than the read position: d >= 1.
    float readHermite(float d) const {
        d = clampDelay(d, 1.0f);
        const int i = static_cast<int>(std::floor(d));
        const float f = d - static_cast<float>(i);
        const float ym1 = at(i - 1), y0 = at(i), y1 = at(i + 1), y2 = at(i + 2);
        const float c0 = y0;
        const float c1 = 0.5f * (y1 - ym1);
        const float c2 = ym1 - 2.5f * y0 + 2.0f * y1 - 0.5f * y2;
        const float c3 = 0.5f * (y2 - ym1) + 1.5f * (y0 - y1);
        return ((c3 * f + c2) * f + c1) * f + c0;
    }

private:
    float at(int k) const { return buf_[static_cast<size_t>((pos_ - k) & mask_)]; }
    float clampDelay(float d, float lo) const { return d < lo ? lo : (d > maxDelay_ ? maxDelay_ : d); }
    std::vector<float> buf_;
    int mask_ = 0, pos_ = 0;
    float maxDelay_ = 0.0f;
};

}  // namespace td
