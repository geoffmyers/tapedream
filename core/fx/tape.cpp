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
    silentRun_ = 0;
    prevTotL_ = 0.0f;
    metersPrimed_ = false;
    deriveRandom();
}

void TapeMachine::reseed(std::uint64_t seed, std::uint64_t counter) {
    seed_ = seed;
    counter_ = counter;
    if (!metersPrimed_) { deriveRandom(); return; }   // nothing has run: replaces the trajectory outright
    rnd_.begin().key(seed_, counter_, sr_);
}

void TapeMachine::deriveRandom() {
    rnd_.collapse();
    rnd_.setFadeSamples(static_cast<long>(kRekeyFadeSeconds * sr_));
    rnd_.at(0).key(seed_, counter_, sr_);
}

void TapeMachine::TapeRandom::key(std::uint64_t seed, std::uint64_t gridCounter, float sampleRate) {
    *this = TapeRandom{};
    for (RandomStream* rs : {&rsWowRate, &rsWowAmp, &rsFl1, &rsFl2, &rsDrift, &rsSagTimer, &rsSagDepth,
                             &rsDropTimer, &rsDropLen, &rsAzDelay, &rsAzTilt, &rsPrint, &rsPhases})
        rs->reseed(seed, gridCounter);
    srWowRate.setRate(0.2f, sampleRate);
    srWowAmp.setRate(0.15f, sampleRate);
    srFl1.setRate(0.6f, sampleRate);
    srFl2.setRate(0.8f, sampleRate);
    srDrift.setRate(0.1f, sampleRate);
    srAzDelay.setRate(0.1f, sampleRate);
    srAzTilt.setRate(0.07f, sampleRate);
    srPrint.setRate(0.15f, sampleRate);
    for (int c = 0; c < 2; ++c) {
        ph[c][0] = rsPhases.nextUniform();
        ph[c][1] = rsPhases.nextUniform();
        ph[c][2] = rsPhases.nextUniform();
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

void TapeMachine::tickRandom(TapeRandom& r, const ModCtx& k, Mod& m) {
        const float sRate = r.srWowRate.tick(r.rsWowRate);
        const float wowHz = 0.3f * fastExp2((sRate + 1.0f) * 1.160964f);   // 0.3 .. 1.5 Hz
        const float wowAmp = 0.85f + 0.15f * unit(r.srWowAmp.tick(r.rsWowAmp));
        const float s1 = r.srFl1.tick(r.rsFl1), s2 = r.srFl2.tick(r.rsFl2);
        const float fl1Hz = 8.0f * (1.0f + 0.05f * s1), fl2Hz = 13.0f * (1.0f + 0.05f * s2);
        const float fl1Amp = 0.62f * (0.8f + 0.2f * unit(s1)), fl2Amp = 0.38f * (0.75f + 0.25f * unit(s2));
        const float driftS = r.srDrift.tick(r.rsDrift);
        const float azDelay = unit(r.srAzDelay.tick(r.rsAzDelay)), azTilt = unit(r.srAzTilt.tick(r.rsAzTilt));
        const float printLvl = 0.85f + 0.15f * unit(r.srPrint.tick(r.rsPrint));

        // sag event: a pitch dip (300 ms fall, 900 ms recover)
        float sagEpsNow = 0.0f;
        if (!r.sagActive) {
            if (k.sagP > 0.0f && r.sagTimer.advance(0.25f * k.sagP * k.invSr, r.rsSagTimer)) {
                r.sagActive = true;
                r.sagT = 0.0f;
                r.sagDepth = k.sagEps * (0.45f + 0.55f * r.rsSagDepth.nextUniform());
            }
        }
        if (r.sagActive) {
            float e;
            if (r.sagT < 0.3f) e = smoothstep(r.sagT / 0.3f);
            else if (r.sagT < 1.2f) e = 1.0f - smoothstep((r.sagT - 0.3f) / 0.9f);
            else { e = 0.0f; r.sagActive = false; }
            sagEpsNow = r.sagDepth * e;
            r.sagT += k.invSr;
        }
        const float driftEps = kEpsDrift * k.drift * driftS;

        // dropout event
        float dropEnv = 0.0f;
        if (!r.dropActive) {
            if (k.dropRate > 0.0f && r.dropTimer.advance(k.dropRate * k.invSr, r.rsDropTimer)) {
                r.dropActive = true;
                r.dropPos = 0;
                const float len = 0.02f * fastExp2(r.rsDropLen.nextUniform() * 4.3219281f);   // 20 .. 400 ms
                r.dropLen = static_cast<int>(len * k.sr);
            }
        }
        if (r.dropActive) {
            const int ramp = static_cast<int>(0.005f * k.sr);
            if (r.dropPos >= r.dropLen) r.dropActive = false;
            else if (r.dropPos < ramp) dropEnv = smoothstep(static_cast<float>(r.dropPos) / static_cast<float>(ramp));
            else if (r.dropPos > r.dropLen - ramp) dropEnv = smoothstep(static_cast<float>(r.dropLen - r.dropPos) / static_cast<float>(ramp));
            else dropEnv = 1.0f;
            ++r.dropPos;
        }

    // Per channel: the oscillator phases and the read-offset integral (see the header).
    for (int c = 0; c < 2; ++c) {
        const float rateScale = c == 0 ? 1.0f : 1.08f;
        const float wf = wowHz * rateScale;
        r.ph[c][0] = wrap01(r.ph[c][0] + wf * k.invSr);
        const float f1 = fl1Hz * (c == 0 ? 1.0f : 1.03f), f2 = fl2Hz * (c == 0 ? 1.0f : 0.97f);
        r.ph[c][1] = wrap01(r.ph[c][1] + f1 * k.invSr);
        r.ph[c][2] = wrap01(r.ph[c][2] + f2 * k.invSr);
        // Speed deviation (pitch ratio - 1) of each source; the read-delay offset is its integral
        // (delay grows while the tape runs slow), leaking back toward the centre over 8 s.
        const float wowEps = wowAmp * k.epsWow * fastSin2Pi(r.ph[c][0]);
        const float flEps = k.epsFl * (fl1Amp * fastSin2Pi(r.ph[c][1]) + fl2Amp * fastSin2Pi(r.ph[c][2]));
        float& o = r.off[c];
        o += -(wowEps + flEps + driftEps - sagEpsNow) - o * k.leak;
        if (o < 1e-9f && o > -1e-9f) o = 0.0f;
        m.off[c] = o;
        if (c == 0) m.wowEpsL = wowEps;
    }
    m.azDelay = azDelay;
    m.azTilt = azTilt;
    m.printLvl = printLvl;
    m.dropEnv = dropEnv;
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
    const ModCtx mctx{invSr, sr_, epsWow, epsFl, sagP, sagEps, drift, dropRate, leak};
    const float silentNeeded = std::fmax(0.05f * sr_, target + 0.02f * sr_ + (print >= 0.01f ? preD : 0.0f));

    float snapJump = 0.0f;   // delay jumped by the silence snap: not a tape speed, so the speed meter ignores it
    for (int i = 0; i < n; ++i) {
        // ---- centre delay: slews toward its target; jumps there once the input has been silent
        // long enough that the delay line holds nothing the jump could expose.
        if (std::fabs(l[i]) < 3.16e-5f && std::fabs(r[i]) < 3.16e-5f) { if (silentRun_ < (1L << 30)) ++silentRun_; }
        else silentRun_ = 0;
        if (silentRun_ >= static_cast<long>(silentNeeded)) {
            snapJump += target - centre_;
            centre_ = target;
        } else {
            float dc = (target - centre_) * (invSr / kCentreTau);
            dc = clampf(dc, -kCentreRateLimit, kCentreRateLimit);
            centre_ += dc;
        }

        // ---- random modulators: every live trajectory is stepped, and they blend while a re-key fades in
        Mod mod;
        tickRandom(rnd_.at(0), mctx, mod);
        for (int t = 1; t < rnd_.count(); ++t) {
            Mod mt;
            tickRandom(rnd_.at(t), mctx, mt);
            const float w = rnd_.ramp(t);
            for (int c = 0; c < 2; ++c) mod.off[c] += w * (mt.off[c] - mod.off[c]);
            mod.wowEpsL += w * (mt.wowEpsL - mod.wowEpsL);
            mod.azDelay += w * (mt.azDelay - mod.azDelay);
            mod.azTilt += w * (mt.azTilt - mod.azTilt);
            mod.printLvl += w * (mt.printLvl - mod.printLvl);
            mod.dropEnv += w * (mt.dropEnv - mod.dropEnv);
        }
        rnd_.advance();
        const float dropEnv = mod.dropEnv, azDelay = mod.azDelay, azTilt = mod.azTilt, printLvl = mod.printLvl;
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
            const float o = mod.off[c];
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
            if (c == 0) { totL = read; wowEpsL = mod.wowEpsL; }
        }
        if (!metersPrimed_) { prevTotL_ = totL; metersPrimed_ = true; }
        speed_ = 1.0f - (totL - prevTotL_ - snapJump);
        wowNow_ = clampf(wowEpsL / kEpsWow, -1.0f, 1.0f);
        prevTotL_ = totL;
        dropoutNow_ = dropDepth * dropEnv;
    }
}

}  // namespace td
