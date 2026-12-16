#include "fx/noisefloor.h"

#include <cmath>

#include "dsp/math.h"

namespace td {

namespace {
// Normalisation so that each source has RMS 1 at unit amplitude (measured with the noise_floor_levels test).
constexpr float kHissNorm = 23.4f;
constexpr float kRumbleNorm = 47.9f;
float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
}  // namespace

void NoiseFloor::prepare(float sampleRate) {
    sr_ = sampleRate;
    // Fixed analog corners and a white source whose per-sample variance scales with the rate keep the
    // noise density, and so the level and the spectral shape, the same at every sample rate.
    whiteScale_ = std::sqrt(sampleRate / 48000.0f);
    rumbleScale_ = whiteScale_;
    float fc = 10.0f;
    for (int k = 0; k < kPinkPoles; ++k, fc *= 2.0f) {
        pinkA_[k] = 1.0f - fastExp2(-twoPi * fc / sampleRate * 1.44269504f);
        pinkW_[k] = 1.0f / std::sqrt(fc);
    }
    for (Channel& c : ch_) {
        c.shelf.setHighShelf(6000.0f, sampleRate, 3.0f);
        c.rum1.setCutoff(40.0f, sampleRate);
        c.rum2.setCutoff(40.0f, sampleRate);
        c.crHp.setCutoff(1000.0f, sampleRate);
        c.crLp.setCutoff(8000.0f, sampleRate);
    }
    reset();
}

void NoiseFloor::reset() {
    for (Channel& c : ch_) {
        for (float& v : c.pole) v = 0.0f;
        c.shelf.reset(); c.speedLp.reset(); c.rum1.reset(); c.rum2.reset(); c.crLp.reset(); c.crHp.reset();
        c.pulse = 0.0f; c.pulseLeft = 0; c.humPhase = 0.0f;
    }
    ch_[1].humPhase = 0.11f;
    idle_ = 0;
    gateGain_ = 1.0f;
    crTimer_.reset();
    for (int i = 0; i < 2; ++i) { rsHiss_[i].reseed(seed_, counter_); rsRumble_[i].reseed(seed_, counter_); }
    rsCrTimer_.reseed(seed_, counter_);
    rsCrAmp_.reseed(seed_, counter_);
}

void NoiseFloor::reseed(std::uint64_t seed, std::uint64_t counter) {
    seed_ = seed;
    counter_ = counter;
    for (int i = 0; i < 2; ++i) { rsHiss_[i].reseed(seed_, counter_); rsRumble_[i].reseed(seed_, counter_); }
    rsCrTimer_.reseed(seed_, counter_);
    rsCrAmp_.reseed(seed_, counter_);
    crTimer_.reset();
}

void NoiseFloor::process(float* l, float* r, int n, float tapeSpeed, bool notesActive) {
    float* io[2] = {l, r};
    const float speed = clampf(tapeSpeed, 0.0f, 1.5f);
    const float hissAmp = p_.hiss > 0.0f ? dbToGain(-90.0f + 52.0f * p_.hiss) * clampf(p_.hiss * 50.0f, 0.0f, 1.0f) * std::sqrt(speed) * kHissNorm : 0.0f;
    const float humAmp = p_.hum > 0.0f ? dbToGain(-62.0f + 32.0f * p_.hum) * clampf(p_.hum * 50.0f, 0.0f, 1.0f) * 1.41421356f : 0.0f;
    const float rumAmp = p_.rumble > 0.0f ? dbToGain(-60.0f + 36.0f * p_.rumble) * clampf(p_.rumble * 50.0f, 0.0f, 1.0f) * kRumbleNorm : 0.0f;
    const float crRate = 40.0f * clampf(p_.crackle, 0.0f, 1.0f);
    const float crSize = clampf(p_.crackleSize, 0.0f, 1.0f);
    const int crWidth = 1 + static_cast<int>(crSize * 5.0f * sr_ / 48000.0f);
    const float humHz = p_.hum60 ? 60.0f : 50.0f;
    const float humInc = humHz / sr_;
    const long idleLimit = static_cast<long>(2.0f * sr_);
    const float fadeOut = 1.0f / (0.15f * sr_), fadeIn = 1.0f / (0.02f * sr_);
    for (int c = 0; c < 2; ++c) ch_[c].speedLp.setCutoff(clampf(16000.0f * speed, 200.0f, 0.45f * sr_), sr_);

    for (int i = 0; i < n; ++i) {
        if (notesActive) idle_ = 0; else if (idle_ < idleLimit + 1) ++idle_;
        const bool closed = p_.gate && idle_ > idleLimit;
        if (closed) { gateGain_ -= fadeOut; if (gateGain_ < 0.0f) gateGain_ = 0.0f; }
        else { gateGain_ += fadeIn; if (gateGain_ > 1.0f) gateGain_ = 1.0f; }

        if (crRate > 0.0f && crTimer_.advance(crRate / sr_, rsCrTimer_)) {
            const float a = rsCrAmp_.nextUniform(), who = rsCrAmp_.nextUniform(), sgn = rsCrAmp_.nextBipolar();
            const float amp = (0.15f + 0.85f * a * a * a) * (0.04f + 0.06f * crSize) * (sgn < 0.0f ? -1.0f : 1.0f);
            for (int c = 0; c < 2; ++c) {
                if (who < 0.6f || (c == 0) == (who < 0.8f)) { ch_[c].pulse = amp; ch_[c].pulseLeft = crWidth; }
            }
        }

        for (int c = 0; c < 2; ++c) {
            Channel& ch = ch_[c];
            float v = 0.0f;
            if (hissAmp > 0.0f) {
                const float w = rsHiss_[c].nextBipolar();
                float pink = 0.0f;
                for (int k = 0; k < kPinkPoles; ++k) {
                    ch.pole[k] += pinkA_[k] * (w - ch.pole[k]);
                    pink += pinkW_[k] * ch.pole[k];
                }
                pink *= whiteScale_;
                pink = ch.shelf.process(pink);
                v += ch.speedLp.process(pink) * hissAmp;
            }
            if (humAmp > 0.0f) {
                ch.humPhase += humInc;
                if (ch.humPhase >= 1.0f) ch.humPhase -= 1.0f;
                const float p = ch.humPhase;
                v += humAmp * (fastSin2Pi(p) + 0.45f * fastSin2Pi(2.0f * p + 0.11f) + 0.25f * fastSin2Pi(3.0f * p + 0.31f));
            }
            if (rumAmp > 0.0f) {
                const float w = rsRumble_[c].nextBipolar();
                v += ch.rum2.process(ch.rum1.process(w)) * rumAmp * rumbleScale_;
            }
            float imp = 0.0f;
            if (ch.pulseLeft > 0) { imp = ch.pulse; --ch.pulseLeft; }
            const float cr = ch.crLp.process(ch.crHp.process(imp));
            v += cr;
            io[c][i] += gateGain_ * v;
        }
    }
}

}  // namespace td
