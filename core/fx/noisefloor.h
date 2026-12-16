// Playback noise floor, added after the tape machine: hiss (pink noise, +3 dB shelf at 6 kHz; its
// lowpass corner follows the tape speed and its level follows the square root of the speed; hum,
// crackle and rumble do not follow it), mains hum with 2nd and 3rd harmonics, crackle
// (sparse impulses band-limited to 1..8 kHz) and rumble (noise below 40 Hz). Every level is an
// effective (Age-scaled) value; at 0 the stage adds exactly nothing.
// Gate: with `gate` set, the floor fades out (150 ms) once no voice has sounded for 2 s and returns
// within 20 ms of the next note.
#pragma once
#include <cstdint>

#include "dsp/filters.h"
#include "dsp/poisson.h"
#include "dsp/rng.h"

namespace td {

struct NoiseParams {
    float hiss = 0, hum = 0, crackle = 0, rumble = 0;
    float crackleSize = 0.4f;
    bool hum60 = true;   // false: 50 Hz
    bool gate = false;
};

class NoiseFloor {
public:
    void prepare(float sampleRate);
    void reset();
    void reseed(std::uint64_t seed, std::uint64_t counter);
    void setParams(const NoiseParams& p) { p_ = p; }
    // Adds the floor to l/r. tapeSpeed and notesActive are held values from the grid tick.
    void process(float* l, float* r, int n, float tapeSpeed, bool notesActive);

private:
    static constexpr int kPinkPoles = 12;   // corners 10 Hz x 2^k, weight 1/sqrt(corner): 1/f power spectrum
    struct Channel {
        float pole[kPinkPoles] = {};     // pink noise: bank of one-pole low-passes on white
        Biquad shelf;
        OnePoleLP speedLp, rum1, rum2, crLp;
        OnePoleHP crHp;
        float pulse = 0.0f;
        int pulseLeft = 0;
        float humPhase = 0.0f;
    };
    float sr_ = 48000.0f;
    float pinkA_[kPinkPoles] = {}, pinkW_[kPinkPoles] = {};
    float whiteScale_ = 1.0f, rumbleScale_ = 1.0f;   // keep levels independent of the sample rate
    NoiseParams p_{};
    Channel ch_[2];
    RandomStream rsHiss_[2] = {RandomStream(streams::kNoiseHissL), RandomStream(streams::kNoiseHissR)};
    RandomStream rsRumble_[2] = {RandomStream(streams::kNoiseRumbleL), RandomStream(streams::kNoiseRumbleR)};
    RandomStream rsCrTimer_{streams::kNoiseCrackleTimer}, rsCrAmp_{streams::kNoiseCrackleAmp};
    PoissonTimer crTimer_;
    std::uint64_t seed_ = 0, counter_ = 0;
    long idle_ = 0;
    float gateGain_ = 1.0f;
};

}  // namespace td
