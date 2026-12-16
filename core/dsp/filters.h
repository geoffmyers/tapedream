// Basic filters. Coefficients come from math.h only (no libm).
#pragma once
#include "dsp/math.h"

namespace td {

class OnePoleLP {
public:
    void setCutoff(float hz, float sr) {
        a_ = 1.0f - fastExp2(-twoPi * hz / sr * 1.44269504f);   // 1 - exp(-2 pi fc / sr)
    }
    float process(float x) { y_ += a_ * (x - y_); if (y_ < 1e-20f && y_ > -1e-20f) y_ = 0.0f; return y_; }
    void reset(float v = 0.0f) { y_ = v; }
private:
    float a_ = 1.0f, y_ = 0.0f;
};

class OnePoleHP {
public:
    void setCutoff(float hz, float sr) { lp_.setCutoff(hz, sr); }
    float process(float x) { return x - lp_.process(x); }
    void reset() { lp_.reset(); }
private:
    OnePoleLP lp_;
};

// RBJ cookbook biquad, transposed direct form II, double state for low-frequency accuracy.
class Biquad {
public:
    // Shelves use shelf slope S = 1 form expressed through q (q = 0.707 -> S = 1).
    void setLowpass(float f, float sr, float q) {
        Trig t = trig(f, sr, q);
        set(((1 - t.c) * 0.5), 1 - t.c, ((1 - t.c) * 0.5), 1 + t.alpha, -2 * t.c, 1 - t.alpha);
    }
    void setHighpass(float f, float sr, float q) {
        Trig t = trig(f, sr, q);
        set(((1 + t.c) * 0.5), -(1 + t.c), ((1 + t.c) * 0.5), 1 + t.alpha, -2 * t.c, 1 - t.alpha);
    }
    void setBandpass(float f, float sr, float q) {   // constant 0 dB peak gain
        Trig t = trig(f, sr, q);
        set(t.alpha, 0, -t.alpha, 1 + t.alpha, -2 * t.c, 1 - t.alpha);
    }
    void setPeak(float f, float sr, float q, float gainDb) {
        Trig t = trig(f, sr, q);
        const double A = fastExp2(gainDb * 0.0830482f);          // 10^(dB/40)
        set(1 + t.alpha * A, -2 * t.c, 1 - t.alpha * A, 1 + t.alpha / A, -2 * t.c, 1 - t.alpha / A);
    }
    void setLowShelf(float f, float sr, float gainDb, float q = 0.70710678f) {
        Trig t = trig(f, sr, q);
        const double A = fastExp2(gainDb * 0.0830482f);
        const double k = 2.0 * std::sqrt(A) * t.alpha;
        set(A * ((A + 1) - (A - 1) * t.c + k), 2 * A * ((A - 1) - (A + 1) * t.c),
            A * ((A + 1) - (A - 1) * t.c - k), (A + 1) + (A - 1) * t.c + k,
            -2 * ((A - 1) + (A + 1) * t.c), (A + 1) + (A - 1) * t.c - k);
    }
    void setHighShelf(float f, float sr, float gainDb, float q = 0.70710678f) {
        Trig t = trig(f, sr, q);
        const double A = fastExp2(gainDb * 0.0830482f);
        const double k = 2.0 * std::sqrt(A) * t.alpha;
        set(A * ((A + 1) + (A - 1) * t.c + k), -2 * A * ((A - 1) + (A + 1) * t.c),
            A * ((A + 1) + (A - 1) * t.c - k), (A + 1) - (A - 1) * t.c + k,
            2 * ((A - 1) - (A + 1) * t.c), (A + 1) - (A - 1) * t.c - k);
    }
    float process(float x) {
        const double in = x;
        const double y = b0_ * in + z1_;
        z1_ = b1_ * in - a1_ * y + z2_;
        z2_ = b2_ * in - a2_ * y;
        if (z1_ < 1e-30 && z1_ > -1e-30) z1_ = 0.0;
        if (z2_ < 1e-30 && z2_ > -1e-30) z2_ = 0.0;
        return static_cast<float>(y);
    }
    void reset() { z1_ = z2_ = 0.0; }

private:
    struct Trig { double c, alpha; };
    static Trig trig(float f, float sr, float q) {
        const float w = f / sr;                                  // w0 / (2 pi)
        return {fastCos2Pi(w), static_cast<double>(fastSin2Pi(w)) / (2.0 * q)};
    }
    void set(double b0, double b1, double b2, double a0, double a1, double a2) {
        const double r = 1.0 / a0;
        b0_ = b0 * r; b1_ = b1 * r; b2_ = b2 * r; a1_ = a1 * r; a2_ = a2 * r;
    }
    double b0_ = 1, b1_ = 0, b2_ = 0, a1_ = 0, a2_ = 0, z1_ = 0, z2_ = 0;
};

// y[n] = x[n] - x[n-1] + R y[n-1]
class DcBlocker {
public:
    void setCutoff(float hz, float sr) { r_ = 1.0f - twoPi * hz / sr; }
    float process(float x) {
        const float y = x - x1_ + r_ * y1_;
        x1_ = x; y1_ = (y < 1e-20f && y > -1e-20f) ? 0.0f : y;
        return y;
    }
    void reset() { x1_ = y1_ = 0.0f; }
private:
    float r_ = 0.995f, x1_ = 0.0f, y1_ = 0.0f;
};

}  // namespace td
