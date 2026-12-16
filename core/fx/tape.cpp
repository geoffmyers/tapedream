#include "fx/tape.h"

#include "dsp/math.h"

namespace td {

namespace {

constexpr int kFixedLatency = Oversampler2x::kLatency;   // samples the saturation stage adds (dry path matches)
constexpr float kBaseCentreSec = 0.0015f;
constexpr float kPreEchoSec = 0.070f;
constexpr float kCentreRateLimit = 0.006f;               // samples per sample: ~10 cents of speed error
constexpr float kCentreTau = 2.0f;                       // s

// Severe ranges at effective 1.0, as pitch-ratio deviation: cents * ln2 / 1200.
constexpr float kEpsWow = 0.034657359f;      // 60 cents
constexpr float kEpsFlutter = 0.0069314718f; // 12 cents
constexpr float kEpsSag = 0.046209812f;      // 80 cents
constexpr float kEpsDrift = 0.014446f;       // 25 cents
// Negative delay excursion headroom per unit depth (seconds) the centre makes room for. Wow:
// eps / (2 pi 0.3 Hz) plus margin; drift is partly compressed (soft limit) rather than fully housed.
constexpr float kHeadWow = 0.0200f, kHeadFlutter = 0.0002f, kHeadDrift = 0.060f;
constexpr float kLeakTau = 8.0f;             // s, offset leak back to the centre
constexpr float kMaxWowTotal = 2.0f;

float clampf(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
float smoothstep(float t) { t = clampf(t, 0.0f, 1.0f); return t * t * (3.0f - 2.0f * t); }
float wrap01(float x) { return x - std::floor(x); }
float unit(float s) { return 0.5f * (s + 1.0f); }   // [-1,1] -> [0,1]

}  // namespace

void TapeMachine::Channel::clear() {
    line.clear();
    os.reset();
    dc.reset();
    bump.reset();
    hf1.reset(); hf2.reset(); dropLp.reset(); tiltLp.reset(); prLp.reset(); prHp.reset();
    for (float& v : ring) v = 0.0f;
    ringPos = 0;
}

void TapeMachine::prepare(float sampleRate, int maxBlock) {
    sr_ = sampleRate;
    for (Channel& c : ch_) {
        c.line.prepare(static_cast<int>(10.0f * sampleRate));
        c.os.prepare(maxBlock);
        c.dc.setCutoff(5.0f, sampleRate);
        c.dropLp.setCutoff(2000.0f, sampleRate);
        c.tiltLp.setCutoff(6000.0f, sampleRate);
        c.prHp.setCutoff(300.0f, sampleRate);
        c.prLp.setCutoff(3000.0f, sampleRate);
    }
    reset();
}

void TapeMachine::reset() {
    for (Channel& c : ch_) c.clear();
    needSnap_ = true;
    centre_ = kBaseCentreSec * sr_;
    speed_ = 1.0f; wowNow_ = 0.0f; dropoutNow_ = 0.0f;
    lastBumpDb_ = -1.0f; lastHfTot_ = -1.0f;
    sagActive_ = false; dropActive_ = false; sagT_ = 0.0f;
    off_[0] = off_[1] = 0.0f; silentRun_ = 0;
    prevTotL_ = 0.0f;
    metersPrimed_ = false;
    deriveRandom();
}

void TapeMachine::reseed(std::uint64_t seed, std::uint64_t counter) {
    seed_ = seed;
    counter_ = counter;
    deriveRandom();
}

void TapeMachine::deriveRandom() {
    for (RandomStream* rs : {&rsWowRate_, &rsWowAmp_, &rsFl1_, &rsFl2_, &rsDrift_, &rsSagTimer_, &rsSagDepth_,
                             &rsDropTimer_, &rsDropLen_, &rsAzDelay_, &rsAzTilt_, &rsPrint_, &rsPhases_})
        rs->reseed(seed_, counter_);
    srWowRate_ = SmoothRandom{}; srWowRate_.setRate(0.2f, sr_);
    srWowAmp_ = SmoothRandom{};  srWowAmp_.setRate(0.15f, sr_);
    srFl1_ = SmoothRandom{};     srFl1_.setRate(0.6f, sr_);
    srFl2_ = SmoothRandom{};     srFl2_.setRate(0.8f, sr_);
    srDrift_ = SmoothRandom{};   srDrift_.setRate(0.1f, sr_);
    srAzDelay_ = SmoothRandom{}; srAzDelay_.setRate(0.1f, sr_);
    srAzTilt_ = SmoothRandom{};  srAzTilt_.setRate(0.07f, sr_);
    srPrint_ = SmoothRandom{};   srPrint_.setRate(0.15f, sr_);
    sagTimer_.reset();
    dropTimer_.reset();
    for (Channel& c : ch_) {
        c.phWow = rsPhases_.nextUniform();
        c.phFl1 = rsPhases_.nextUniform();
        c.phFl2 = rsPhases_.nextUniform();
    }
}

float TapeMachine::centreTarget() const {
    float t = kBaseCentreSec * sr_ + hFl_ + hWow_ + hDrift_;
    if (p_.print >= 0.25f) t += (kPreEchoSec + 0.003f) * sr_;
    return t;
}

void TapeMachine::setParams(const TapeParams& p) {
    p_ = p;
    if (p_.generations < 1.0f) p_.generations = 1.0f;
    const float wowTotal = clampf(p_.wow + p_.extraWow, 0.0f, kMaxWowTotal);
    hFl_ = kHeadFlutter * clampf(p_.flutter, 0.0f, 1.0f) * sr_;
    hWow_ = kHeadWow * wowTotal * sr_;
    hDrift_ = kHeadDrift * clampf(p_.drift, 0.0f, 1.0f) * sr_;
    if (needSnap_) { centre_ = centreTarget(); needSnap_ = false; }

    const float bumpDb = 5.0f * clampf(p_.bump, 0.0f, 1.0f);
    if (bumpDb != lastBumpDb_) {
        lastBumpDb_ = bumpDb;
        if (bumpDb >= 1e-3f)
            for (Channel& c : ch_) c.bump.setPeak(100.0f, sr_, 1.2f, bumpDb);
    }
    const float hf = clampf(p_.hfLoss, 0.0f, 1.0f);
    const float keep = 1.0f - hf;
    const float hfTot = keep > 0.0f ? 1.0f - fastExp2(p_.generations * fastLog2(keep)) : 1.0f;
    if (hfTot != lastHfTot_) {
        lastHfTot_ = hfTot;
        // Corner of the two-pole cascade (its -3 dB point): 20 kHz at 0 down to 3 kHz at 1. Each pole
        // sits 1/0.6436 higher so the cascade, not one pole, has its -3 dB point there.
        float pole = 20000.0f * fastExp2(hfTot * -2.7369657f) * 1.5538f;
        if (pole > 0.45f * sr_) pole = 0.45f * sr_;
        for (Channel& c : ch_) { c.hf1.setCutoff(pole, sr_); c.hf2.setCutoff(pole, sr_); }
    }
}

void TapeMachine::process(float* l, float* r, int n) {
    float* io[2] = {l, r};
    const float invSr = 1.0f / sr_;
    const float preD = kPreEchoSec * sr_;
    const float maxRead = static_cast<float>(ch_[0].line.capacity()) - preD - 16.0f;

    // Per-block constants derived from the (grid-held) parameters.
    const float wowTotal = clampf(p_.wow + p_.extraWow, 0.0f, kMaxWowTotal);
    const float flutter = clampf(p_.flutter, 0.0f, 1.0f), drift = clampf(p_.drift, 0.0f, 1.0f);
    const float sagP = clampf(p_.sag, 0.0f, 1.0f), azim = clampf(p_.azimuth, 0.0f, 1.0f);
    const float print = clampf(p_.print, 0.0f, 1.0f);
    const float dropRate = 2.0f * clampf(p_.dropouts, 0.0f, 1.0f);
    const float dropDepth = clampf(p_.dropoutDepth, 0.0f, 1.0f);
    const float drive = clampf(p_.drive, 0.0f, 1.0f);
    const float satGain = 4.0f * drive * (1.0f + 0.35f * (p_.generations - 1.0f));
    const float bias = 0.15f * drive;
    const float tb = fastTanh(bias);
    const float satNorm = satGain > 1e-3f ? 1.0f / (satGain * (1.0f - tb * tb)) : 1.0f;
    const float satMix = clampf(drive * 20.0f, 0.0f, 1.0f);
    const float bumpOn = lastBumpDb_ >= 1e-3f ? 1.0f : 0.0f;
    const float hfMix = clampf(lastHfTot_ * 50.0f, 0.0f, 1.0f);
    const float tiltMax = 0.5f * azim;
    const float printAmpBase = print * dbToGain(-40.0f + 20.0f * print);
    const float target = centreTarget();
    const float epsWow = kEpsWow * wowTotal, epsFl = kEpsFlutter * flutter;
    const float sagEps = kEpsSag * sagP;
    const float leak = invSr / kLeakTau;
    const float silentNeeded = std::fmax(0.05f * sr_, target + 0.02f * sr_ + (print >= 0.01f ? preD : 0.0f));

    for (int i = 0; i < n; ++i) {
        // ---- centre delay: slews toward its target; jumps there once the input has been silent
        // long enough that the delay line holds nothing the jump could expose.
        if (std::fabs(l[i]) < 3.16e-5f && std::fabs(r[i]) < 3.16e-5f) { if (silentRun_ < (1L << 30)) ++silentRun_; }
        else silentRun_ = 0;
        if (silentRun_ >= static_cast<long>(silentNeeded)) {
            centre_ = target;
        } else {
            float dc = (target - centre_) * (invSr / kCentreTau);
            dc = clampf(dc, -kCentreRateLimit, kCentreRateLimit);
            centre_ += dc;
        }

        // ---- shared random processes
        const float sRate = srWowRate_.tick(rsWowRate_);
        const float wowHz = 0.3f * fastExp2((sRate + 1.0f) * 1.160964f);   // 0.3 .. 1.5 Hz
        const float wowAmp = 0.85f + 0.15f * unit(srWowAmp_.tick(rsWowAmp_));
        const float s1 = srFl1_.tick(rsFl1_), s2 = srFl2_.tick(rsFl2_);
        const float fl1Hz = 8.0f * (1.0f + 0.05f * s1), fl2Hz = 13.0f * (1.0f + 0.05f * s2);
        const float fl1Amp = 0.62f * (0.8f + 0.2f * unit(s1)), fl2Amp = 0.38f * (0.75f + 0.25f * unit(s2));
        const float driftS = srDrift_.tick(rsDrift_);
        const float azDelay = unit(srAzDelay_.tick(rsAzDelay_)), azTilt = unit(srAzTilt_.tick(rsAzTilt_));
        const float printLvl = 0.85f + 0.15f * unit(srPrint_.tick(rsPrint_));

        // sag event: a pitch dip (300 ms fall, 900 ms recover)
        float sagEpsNow = 0.0f;
        if (!sagActive_) {
            if (sagP > 0.0f && sagTimer_.advance(0.25f * sagP * invSr, rsSagTimer_)) {
                sagActive_ = true;
                sagT_ = 0.0f;
                sagDepth_ = sagEps * (0.45f + 0.55f * rsSagDepth_.nextUniform());
            }
        }
        if (sagActive_) {
            float e;
            if (sagT_ < 0.3f) e = smoothstep(sagT_ / 0.3f);
            else if (sagT_ < 1.2f) e = 1.0f - smoothstep((sagT_ - 0.3f) / 0.9f);
            else { e = 0.0f; sagActive_ = false; }
            sagEpsNow = sagDepth_ * e;
            sagT_ += invSr;
        }
        const float driftEps = kEpsDrift * drift * driftS;

        // dropout event
        float dropEnv = 0.0f;
        if (!dropActive_) {
            if (dropRate > 0.0f && dropTimer_.advance(dropRate * invSr, rsDropTimer_)) {
                dropActive_ = true;
                dropPos_ = 0;
                const float len = 0.02f * fastExp2(rsDropLen_.nextUniform() * 4.3219281f);   // 20 .. 400 ms
                dropLen_ = static_cast<int>(len * sr_);
            }
        }
        if (dropActive_) {
            const int ramp = static_cast<int>(0.005f * sr_);
            if (dropPos_ >= dropLen_) dropActive_ = false;
            else if (dropPos_ < ramp) dropEnv = smoothstep(static_cast<float>(dropPos_) / static_cast<float>(ramp));
            else if (dropPos_ > dropLen_ - ramp) dropEnv = smoothstep(static_cast<float>(dropLen_ - dropPos_) / static_cast<float>(ramp));
            else dropEnv = 1.0f;
            ++dropPos_;
        }
        const float dropGain = 1.0f - dropDepth * dropEnv;

        const float printAmp = printAmpBase * printLvl;
        float totL = 0.0f, wowEpsL = 0.0f;

        for (int c = 0; c < 2; ++c) {
            Channel& ch = ch_[c];
            const float x = io[c][i];

            // ---- saturation (wet) with a matching dry path, so the stage is exact at zero drive
            ch.ring[ch.ringPos] = x;
            ch.ringPos = (ch.ringPos + 1) & 15;
            const float dryD = ch.ring[ch.ringPos];
            float sig = dryD;
            if (!bypass_) {
                const float wet = ch.dc.process(ch.os.process(x, [&](float v) {
                    if (satGain <= 1e-3f) return v;
                    return (fastTanh(v * satGain + bias) - tb) * satNorm;
                }));
                sig = dryD + satMix * (wet - dryD);
                if (bumpOn > 0.0f) sig = ch.bump.process(sig);
                const float a = ch.hf1.process(sig);
                const float b = ch.hf2.process(a);
                sig = sig + hfMix * (b - sig);
            }
            ch.line.write(sig);

            // ---- speed modulation: delay (samples) = centre - fixed + sum of bounded modulators
            const float rateScale = c == 0 ? 1.0f : 1.08f;
            const float wf = wowHz * rateScale;
            ch.phWow = wrap01(ch.phWow + wf * invSr);
            const float f1 = fl1Hz * (c == 0 ? 1.0f : 1.03f), f2 = fl2Hz * (c == 0 ? 1.0f : 0.97f);
            ch.phFl1 = wrap01(ch.phFl1 + f1 * invSr);
            ch.phFl2 = wrap01(ch.phFl2 + f2 * invSr);
            // Speed deviation (pitch ratio - 1) of each source; the read-delay offset is its integral
            // (delay grows while the tape runs slow), leaking back toward the centre over 8 s.
            const float wowEps = wowAmp * epsWow * fastSin2Pi(ch.phWow);
            const float flEps = epsFl * (fl1Amp * fastSin2Pi(ch.phFl1) + fl2Amp * fastSin2Pi(ch.phFl2));
            float& o = off_[c];
            o += -(wowEps + flEps + driftEps - sagEpsNow) - o * leak;
            if (o < 1e-9f && o > -1e-9f) o = 0.0f;
            float read = centre_ - static_cast<float>(kFixedLatency);
            if (!bypass_) {
                float oe = o;
                if (oe < 0.0f) {   // soft limit: compress excursions that would run the read past the floor
                    const float room = std::fmax(read - 4.0f, 1.0f);
                    oe = -room * fastTanh(-oe / room);
                }
                read += oe;
                if (c == 1) read += azim * 0.00035f * sr_ * azDelay;
            }
            read = clampf(read, 2.0f, maxRead);
            float y = ch.line.readHermite(read);

            if (!bypass_) {
                // ---- dropouts: gain dip with a 2 kHz low-pass crossfaded in
                const float lp = ch.dropLp.process(y);
                y = (y + dropEnv * (lp - y)) * dropGain;
                // ---- azimuth: right channel loses some highs
                const float tl = ch.tiltLp.process(y);
                if (c == 1) y = y + tiltMax * azTilt * (tl - y);
                // ---- print-through: bandlimited echoes 70 ms either side of the main read
                if (printAmp > 1e-7f) {
                    float e = ch.line.readHermite(read + preD);
                    const float preScale = clampf((read - preD - 0.001f * sr_) / (0.002f * sr_), 0.0f, 1.0f);
                    if (preScale > 0.0f) e += preScale * ch.line.readHermite(read - preD);
                    y += printAmp * ch.prLp.process(ch.prHp.process(e));
                }
            }
            io[c][i] = y;
            if (c == 0) { totL = read; wowEpsL = wowEps; }
        }
        if (!metersPrimed_) { prevTotL_ = totL; metersPrimed_ = true; }
        speed_ = 1.0f - (totL - prevTotL_);
        wowNow_ = clampf(wowEpsL / kEpsWow, -1.0f, 1.0f);
        prevTotL_ = totL;
        dropoutNow_ = dropDepth * dropEnv;
    }
}

}  // namespace td
