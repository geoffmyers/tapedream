// Deterministic float math for the Tapedream engine.
//
// The core never calls libm transcendental functions (their last-bit results differ between
// glibc, Emscripten's musl and Apple libm). Everything here uses only +, -, *, /, comparisons,
// floor and bit casts, which are IEEE-exact on every target, so all three builds agree
// bit for bit. Build flags: -ffp-contract=off, no fast-math.
//
// Polynomial coefficients were fitted offline with Lawson's minimax iteration by
// tools/fit_dsp_coeffs.py (committed) and are pasted below; they are not computed at run time.
#pragma once
#include <bit>
#include <cmath>
#include <cstdint>

namespace td {

inline constexpr float pi = 3.14159265358979323846f;
inline constexpr float twoPi = 6.28318530717958647692f;

// sin(2*pi*phase01) for any finite phase (periodic). Max abs error < 1e-5.
inline float fastSin2Pi(float phase01) {
    float p = phase01 - std::floor(phase01 + 0.5f);        // [-0.5, 0.5)
    if (p > 0.25f) p = 0.5f - p;                            // fold to [-0.25, 0.25]
    else if (p < -0.25f) p = -0.5f - p;
    const float p2 = p * p;
    // sin(2*pi*p) = p * (c0 + c1 p^2 + ... + c4 p^8), tools/fit_dsp_coeffs.py
    float s = 39.7108154f;
    s = s * p2 + -76.5749817f;
    s = s * p2 + 81.6022339f;
    s = s * p2 + -41.3416786f;
    s = s * p2 + 6.28318548f;
    return p * s;
}

inline float fastCos2Pi(float phase01) { return fastSin2Pi(phase01 + 0.25f); }

// 2^x. Relative error < 1e-6 for |x| < 120; clamped outside to avoid overflow and denormals.
inline float fastExp2(float x) {
    if (x < -126.0f) x = -126.0f;
    if (x > 126.0f) x = 126.0f;
    const float n = std::floor(x);
    const float f = x - n;                                  // [0, 1)
    // 2^f = 1 + f * (q0 + q1 f + ... + q5 f^5), tools/fit_dsp_coeffs.py
    float q = 0.00021613088f;
    q = q * f + 0.00124678004f;
    q = q * f + 0.00967545621f;
    q = q * f + 0.0554852784f;
    q = q * f + 0.240229309f;
    q = q * f + 0.693147063f;
    const float m = 1.0f + f * q;
    const std::uint32_t bits = static_cast<std::uint32_t>(static_cast<int>(n) + 127) << 23;
    return m * std::bit_cast<float>(bits);
}

// log2(x) for x > 0 (returns -126 for x <= 0). Absolute error < 1e-6.
inline float fastLog2(float x) {
    if (!(x > 0.0f)) return -126.0f;
    std::uint32_t b = std::bit_cast<std::uint32_t>(x);
    int e = static_cast<int>(b >> 23) - 127;
    b = (b & 0x007FFFFFu) | 0x3F800000u;                    // mantissa in [1, 2)
    float m = std::bit_cast<float>(b);
    if (m > 1.41421356f) { m *= 0.5f; e += 1; }             // m in [0.7071, 1.4142]
    // log2(m) = (2/ln2) * atanh(s), s = (m-1)/(m+1), |s| <= 0.1716
    const float s = (m - 1.0f) / (m + 1.0f);
    const float s2 = s * s;
    float t = 1.0f / 9.0f;
    t = t * s2 + 1.0f / 7.0f;
    t = t * s2 + 1.0f / 5.0f;
    t = t * s2 + 1.0f / 3.0f;
    t = t * s2 + 1.0f;
    return static_cast<float>(e) + 2.88539008f * s * t;
}

// tanh(x). Exactly odd, abs error < 5e-5, saturates to +-1 beyond |x| = 9.
inline float fastTanh(float x) {
    const float a = x < 0.0f ? -x : x;
    float r;
    if (a >= 9.0f) {
        r = 1.0f;
    } else {
        const float e = fastExp2(a * 2.88539008f);          // exp(2a)
        r = (e - 1.0f) / (e + 1.0f);
    }
    return x < 0.0f ? -r : r;
}

// tan(pi * fc / fs) for the zero-delay-feedback filters' prewarp, fc/fs clamped to [0, 0.499].
// Relative error < 1e-4 up to fc = 0.45 fs. Built from the small-angle sin/cos (whose relative
// error stays tiny near 0) so the steep part of the curve keeps its accuracy.
inline float prewarpG(float fc, float fs) {
    float w = fc / fs;
    if (w < 0.0f) w = 0.0f;
    if (w > 0.499f) w = 0.499f;
    if (w <= 0.25f) return fastSin2Pi(0.5f * w) / fastCos2Pi(0.5f * w);
    const float v = 0.5f - w;                               // tan(pi w) = cot(pi v)
    return fastCos2Pi(0.5f * v) / fastSin2Pi(0.5f * v);
}

inline float dbToGain(float db) { return fastExp2(db * 0.166096405f); }          // 10^(db/20)
inline float gainToDb(float g) { return 6.02059991f * fastLog2(g); }             // 20 log10(g)
inline float semitonesToRatio(float st) { return fastExp2(st * (1.0f / 12.0f)); }

}  // namespace td
