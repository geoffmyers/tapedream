// Tape machine: warm, worn playback. Stage order per channel:
//   saturation (2x oversampled, asymmetric soft clip, generation-scaled)
//   -> head bump -> HF loss (two cascaded one-poles) -> speed modulation (delay line, Hermite)
//   -> dropouts -> azimuth (right channel) -> print-through.
// Every parameter is an EFFECTIVE value (Age already applied). At all-zero parameters every stage is
// an exact identity, so the machine is a pure delay of `centreDelayMs()`.
//
// Speed modulation works in the SPEED domain: wow (incl. the mod wheel), flutter, drift and sag each
// produce a pitch-ratio deviation (cents x ln2/1200, severe ranges at effective 1.0), so a depth
// change changes the pitch deviation directly and can never swoop. The read-delay offset is the
// integral of the total deviation (the line is read slower while the tape runs slow), leaking back
// to the centre with an 8 s time constant. The leak is a high-pass on the pitch at 0.02 Hz: a tiny
// bias (well under 1 % of the deviation for wow and flutter, a few cents of catch-up after a sag).
// If the offset would push the read below its floor it is compressed smoothly (tanh soft limit),
// so before the centre has slewed out, excursions toward shorter delay are softened, never clipped.
//
// Latency: the centre delay is 1.5 ms plus the headroom the current depths need (wow incl. the wheel
// 20 ms per unit, flutter 0.2 ms, drift 60 ms; sag only lengthens the delay and needs none), plus
// 73 ms while print-through >= 0.25 wants its pre-echo. The centre slews toward that target with a
// 2 s time constant, limited to 0.006 samples/sample (about 10 cents of speed error), and jumps
// straight to it whenever the input has been below -90 dBFS for long enough that the delay line
// holds nothing the jump could expose (>= 50 ms, and >= target + 20 ms), and on reset().
//
// Print-through: the post-echo reads the same delay line 70 ms MORE delayed than the main read
// (always available). The pre-echo reads it 70 ms LESS delayed, which needs a read delay beyond
// 70 ms; it fades out smoothly whenever the actual read delay is too short for it (omitted).
#pragma once
#include <cstdint>

#include "dsp/delay.h"
#include "dsp/filters.h"
#include "dsp/oversampler.h"
#include "dsp/poisson.h"
#include "dsp/rng.h"
#include "dsp/trajectory.h"

namespace td {

struct TapeParams {
    float drive = 0, bump = 0, hfLoss = 0, wow = 0, flutter = 0, drift = 0, sag = 0, dropouts = 0;
    float dropoutDepth = 0, azimuth = 0, print = 0;
    float generations = 1;   // >= 1
    float extraWow = 0;      // mod wheel, added to wow
};

class TapeMachine {
public:
    void prepare(float sampleRate, int maxBlock);   // allocates (10 s delay line per channel)
    void reset();                                   // clears audio state; random state re-derived from the stored seed
    void setParams(const TapeParams& p);            // call on the control grid
    // Re-keys every random process to `gridCounter` (song position in grid ticks). The old random
    // trajectory keeps running and the new one fades in over 2 s (see dsp/trajectory.h); with nothing
    // processed yet it simply replaces it.
    void reseed(std::uint64_t seed, std::uint64_t gridCounter);
    void setTransportSpeed(float speed01) { transport_ = speed01; }   // set by the tape stop each grid tick (1 at rest)
    void setBypassForTest(bool b) { bypass_ = b; }   // test only: pure delay at the same centre
    void process(float* l, float* r, int n);

    float speedNow() const { return speed_ * transport_; }   // playback speed ratio, 1 +- modulation
    float wowNow() const { return wowNow_; }                 // wow pitch deviation / severe range, -1..1
    float dropoutNow() const { return dropoutNow_; }         // current dropout depth 0..1
    float centreDelayMs() const { return centre_ * 1000.0f / sr_; }

private:
    // Everything the tape draws at random, as one trajectory that is a pure function of (seed, grid position).
    struct TapeRandom {
        RandomStream rsWowRate{streams::kTapeWowRate}, rsWowAmp{streams::kTapeWowAmp},
            rsFl1{streams::kTapeFlutterAmp1}, rsFl2{streams::kTapeFlutterAmp2}, rsDrift{streams::kTapeDrift},
            rsSagTimer{streams::kTapeSagTimer}, rsSagDepth{streams::kTapeSagDepth},
            rsDropTimer{streams::kTapeDropoutTimer}, rsDropLen{streams::kTapeDropoutLength},
            rsAzDelay{streams::kTapeAzimuthDelay}, rsAzTilt{streams::kTapeAzimuthTilt},
            rsPrint{streams::kTapePrintLevel}, rsPhases{streams::kTapePhases};
        SmoothRandom srWowRate, srWowAmp, srFl1, srFl2, srDrift, srAzDelay, srAzTilt, srPrint;
        PoissonTimer sagTimer, dropTimer;
        bool sagActive = false;            // sag event: pitch dip (300 ms fall, 900 ms recover)
        float sagT = 0.0f, sagDepth = 0.0f;
        bool dropActive = false;           // dropout event
        int dropPos = 0, dropLen = 0;
        float ph[2][3] = {};               // wow, flutter 1, flutter 2 phases per channel
        float off[2] = {0.0f, 0.0f};       // read-delay offset per channel (samples): integral of the speed deviation
        void key(std::uint64_t seed, std::uint64_t gridCounter, float sampleRate);
    };
    // What one trajectory produces for one sample; trajectories blend linearly field by field.
    struct Mod {
        float off[2] = {0.0f, 0.0f};
        float wowEpsL = 0.0f, azDelay = 0.0f, azTilt = 0.0f, printLvl = 1.0f, dropEnv = 0.0f;
    };
    struct ModCtx {
        float invSr, sr, epsWow, epsFl, sagP, sagEps, drift, dropRate, leak;
    };
    static void tickRandom(TapeRandom& r, const ModCtx& k, Mod& m);

    struct Channel {
        DelayLine line;
        Oversampler2x os;
        DcBlocker dc;
        Biquad bump;
        OnePoleLP hf1, hf2, dropLp, tiltLp, prLp;
        OnePoleHP prHp;
        float ring[16] = {};
        int ringPos = 0;
        void clear();
    };

    void deriveRandom();
    float centreTarget() const;

    float sr_ = 48000.0f;
    TapeParams p_{};
    bool bypass_ = false, needSnap_ = true;
    float transport_ = 1.0f, speed_ = 1.0f, wowNow_ = 0.0f, dropoutNow_ = 0.0f;
    float centre_ = 72.0f;          // samples, total latency at zero modulation
    float hFl_ = 0, hWow_ = 0, hDrift_ = 0;   // negative-excursion headroom per source, samples
    long silentRun_ = 0;            // consecutive input samples below -90 dBFS
    float lastBumpDb_ = -1.0f, lastHfTot_ = -1.0f;
    std::uint64_t seed_ = 0, counter_ = 0;

    Channel ch_[2];
    Trajectories<TapeRandom> rnd_;
    float prevTotL_ = 0.0f;
    bool metersPrimed_ = false;
};

}  // namespace td
