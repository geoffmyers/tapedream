// 2x oversampler for nonlinearities.
//
// Choice: 31-tap linear-phase FIR half-band (Kaiser beta 5.5, coefficients from
// tools/fit_dsp_coeffs.py), used for both interpolation and decimation. Chosen over a
// polyphase IIR because it has exactly constant, frequency-independent latency, no
// recursive state to denormal or drift, and trivial determinism.
// Stopband about -55 dB above 30 kHz at 96 kHz; passband flat within 0.05 dB to 18 kHz at 48 kHz
// (the up/down cascade is not a pure delay: its impulse response is a 0.93 centre tap with
// symmetric sidelobes, unity gain at DC).
// Latency: 15 samples at the base rate, exactly (15 taps each side at 2x, two filters).
#pragma once

namespace td {
namespace detail {
// The symmetric 31-tap half-band (taps 0..15 pasted from tools/fit_dsp_coeffs.py, mirrored).
struct Halfband31 {
    float h[31];
    constexpr Halfband31() : h() {
        constexpr float half[16] = {
            -0.000497026776f, 0.0f, 0.00228058547f, 0.0f, -0.00612424314f, 0.0f, 0.0132626919f, 0.0f,
            -0.025707176f, 0.0f, 0.0479542986f, 0.0f, -0.095974572f, 0.0f, 0.314805448f, 0.5f};
        for (int k = 0; k < 16; ++k) { h[k] = half[k]; h[30 - k] = half[k]; }
    }
    constexpr float operator[](int i) const { return h[i]; }
};
inline constexpr Halfband31 kHalfband31{};
}  // namespace detail

class Oversampler2x {
public:
    static constexpr int kLatency = 15;
    void prepare(int /*maxBlock*/) { reset(); }
    void reset() {
        for (float& v : x_) v = 0.0f;
        for (float& v : w_) v = 0.0f;
        xi_ = wi_ = 0;
    }
    int latencySamples() const { return kLatency; }

    template <class F>
    float process(float x, F&& nonlinearity) {
        // Upsample (zero stuffing + half-band, gain 2). History x_[xi_-j] = x[n-j].
        xi_ = (xi_ + 1) & 15;
        x_[xi_] = x;
        float even = 0.0f;
        for (int j = 0; j < 16; ++j) even += kH[2 * j] * x_[(xi_ - j) & 15];
        const float a0 = nonlinearity(2.0f * even);
        const float a1 = nonlinearity(2.0f * kH[15] * x_[(xi_ - 7) & 15]);
        // Decimate: push a0, filter, then push a1 (output phase = even samples, exact latency).
        push(a0);
        float y = kH[15] * w_[(wi_ - 15) & 31];
        for (int k = 0; k < 16; ++k) y += kH[2 * k] * w_[(wi_ - 2 * k) & 31];
        push(a1);
        return y;
    }

private:
    void push(float v) { wi_ = (wi_ + 1) & 31; w_[wi_] = v; }
    static constexpr const auto& kH = detail::kHalfband31;

    float x_[16] = {};
    float w_[32] = {};
    int xi_ = 0, wi_ = 0;
};

}  // namespace td
