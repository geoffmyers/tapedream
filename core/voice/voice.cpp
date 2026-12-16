#include "voice/voice.h"

#include <cmath>

#include "dsp/math.h"

namespace td {

namespace {
int msToSamples(float ms, float sr) {
    const int n = static_cast<int>(std::floor(ms * 0.001f * sr + 0.5f));
    return n < 1 ? 1 : n;
}

constexpr float kMixGain = 0.2f;   // oscillator mix level into the filter

float fclamp(float v, float lo, float hi) { return v < lo ? lo : (v > hi ? hi : v); }
}  // namespace

VoiceVariance VoiceVariance::forKey(std::uint64_t key) {
    const std::uint32_t stream = streams::kVoiceVariance;
    VoiceVariance v;
    v.tuneCents = bipolar(hash64(key, stream, 0)) * 6.0f;
    v.cutoffMul = 1.0f + bipolar(hash64(key, stream, 1)) * 0.08f;
    v.envTimeMul = 1.0f + bipolar(hash64(key, stream, 2)) * 0.10f;
    return v;
}

void Voice::prepare(double sampleRate, int index) {
    sampleRate_ = static_cast<float>(sampleRate);
    index_ = index;
    osc1_.prepare(sampleRate_);
    osc2_.prepare(sampleRate_);
    aenv_.prepare(sampleRate_);
    fenv_.prepare(sampleRate_);
    ladder_.prepare(sampleRate_);
    lfo_[0].prepare(sampleRate_);
    lfo_[1].prepare(sampleRate_);
    noise_ = NoiseSource(streams::kVoiceNoise);
    driftRs_ = RandomStream(streams::kVoiceDrift);
    reset();
}

void Voice::reset() {
    stage_ = Stage::Idle;
    velocity01_ = 0.0f;
    fadeGain_ = 1.0f;
    fadeStep_ = 0.0f;
    fadeLeft_ = 0;
    glideOffset_ = 0.0f;
    hasPrev_ = false;
    unison_ = false;
    unisonPos_ = 0.0f;
    unisonGain_ = 1.0f;
    pan_ = 0.0f;
    aenv_.reset();
    fenv_.reset();
    hp_.reset();
    ladder_.reset();
    lastHpf_ = -1.0f;
    osc1_.reset();
    osc2_.reset();
    noise_.clearState();
    ctrl_ = 0;
    driftValue_ = 0.0f;
    lfo_[0].reset();
    lfo_[1].reset();
    noteCount_ = 0;
    retrigger_ = false;
    noteRandom_ = 0.0f;
}

// Every random draw of a note (variance, drift, noise, LFO random and start phases, note_random) is keyed by
// (variation, the grid position the note starts at, the note number, its unison rank), never by the voice
// slot or what the voice did before: a bounce from a song position plays the same notes the same way
// whatever was ringing, and whichever voice the allocator picked.
void Voice::startNoteRandom(const VoiceParams& p) {
    const std::uint64_t rank = unison_ ? static_cast<std::uint64_t>((unisonPos_ + 1.0f) * 100.0f + 0.5f) & 255u : 0u;
    const std::uint64_t key = hash64(hash64(p.variation, streams::kVoiceNoteKey, p.gridNow), streams::kVoiceNoteKey,
                                     static_cast<std::uint64_t>(note_) * 256u + rank);
    varUnit_ = VoiceVariance::forKey(key);
    driftRs_.reseed(key, 0);
    drift_ = SmoothRandom{};
    drift_.setRate(kDriftRateHz * static_cast<float>(kControlCell), sampleRate_);
    noise_.reseed(key, 0);
    noise_.clearState();
    lfo_[0].seed(key, streams::kVoiceLfo1Random, 0);
    lfo_[1].seed(key, streams::kVoiceLfo2Random, 0);
    ctrl_ = 0;
    driftValue_ = 0.0f;
    lfo_[0].retrigger(uniform01(hash64(key, streams::kVoiceLfoPhase, 0)));
    lfo_[1].retrigger(uniform01(hash64(key, streams::kVoiceLfoPhase, 1)));
    noteRandom_ = bipolar(hash64(key, streams::kVoiceNoteRandom, 0));
}

void Voice::noteOn(int note, float velocity, bool glide) {
    const float prevPitch = static_cast<float>(note_) + glideOffset_;
    glideOffset_ = (glide && hasPrev_) ? prevPitch - static_cast<float>(note) : 0.0f;
    hasPrev_ = true;
    note_ = note;
    velocity01_ = velocity * (1.0f / 127.0f);
    osc1_.reset();
    osc2_.reset();
    hp_.reset();
    ladder_.reset();
    aenv_.reset();
    fenv_.reset();
    aenv_.gate(true, velocity01_);
    fenv_.gate(true, velocity01_);
    fadeGain_ = 1.0f;
    fadeLeft_ = 0;
    stage_ = Stage::Playing;
    ++noteCount_;
    retrigger_ = true;
}

void Voice::legatoNote(int note) {
    glideOffset_ += static_cast<float>(note_ - note);
    note_ = note;
}

void Voice::startFadeOut(float ms) {
    if (stage_ == Stage::Idle) return;
    const int n = msToSamples(ms, sampleRate_);
    // An in-progress fade is only ever shortened (a steal must not wait out a long fade).
    if (stage_ == Stage::FadeOut && n >= fadeLeft_) return;
    fadeLeft_ = n;
    fadeStep_ = fadeGain_ / static_cast<float>(n);
    stage_ = Stage::FadeOut;
}

void Voice::noteOff() {
    if (stage_ != Stage::Playing) return;
    aenv_.gate(false);
    fenv_.gate(false);
}

void Voice::render(float* l, float* r, int n, const VoiceParams& p) {
    if (stage_ == Stage::Idle) return;
    if (retrigger_) {
        retrigger_ = false;
        startNoteRandom(p);
    }

    const VoiceVariance var = varUnit_.scaled(p.voiceVariance);
    const float driftScale = kDriftCents * p.drift;
    const float cellRecip = 1.0f / static_cast<float>(kControlCell);
    const float bendStep = (p.bendSemitones - p.bendPrevSemitones) * cellRecip;
    const float pressureStep = (p.pressure - p.pressurePrev) * cellRecip;

    // Envelope times carry the voice's variance; everything else here is constant for the call.
    const float tm = var.envTimeMul;
    fenv_.setADSR(p.fenvAttack * tm, p.fenvDecay * tm, p.fenvSustain, p.fenvRelease * tm);
    aenv_.setADSR(p.aenvAttack * tm, p.aenvDecay * tm, p.aenvSustain, p.aenvRelease * tm);
    if (p.hpf != lastHpf_) { hp_.setCutoff(p.hpf, sampleRate_); lastHpf_ = p.hpf; }
    const float baseCutoff = p.cutoff * var.cutoffMul;
    const float constOctaves = p.keyTrack * static_cast<float>(note_ - 60) * (1.0f / 12.0f) +
                               velocity01_ * p.filterVelocity * 2.0f;
    const float velGain = 1.0f - p.ampVelocity + p.ampVelocity * velocity01_;

    // Glide: an exponential approach whose offset is within 10 cents of the target (1200 / 120)
    // after p.glide seconds (time constant glide / ln 120).
    const float glideCoef = fastExp2(-6.9074f / (p.glide * sampleRate_));
    // Unison position -> detune and pan; equal-power pan scaled to 1.0 per side at the centre,
    // so a centred voice (poly, mono) is untouched.
    const float unisonCents = unison_ ? unisonPos_ * p.unisonDetune : 0.0f;
    pan_ = unison_ ? unisonPos_ * p.unisonSpread : 0.0f;
    float gainL = 1.0f, gainR = 1.0f;
    if (pan_ != 0.0f) {
        const float ph = (pan_ + 1.0f) * 0.125f;
        gainL = fastCos2Pi(ph) * 1.41421356f;
        gainR = fastSin2Pi(ph) * 1.41421356f;
    }
    gainL *= unisonGain_;
    gainR *= unisonGain_;

    // Modulation set-up, constant for the call.
    const bool vib = p.vibratoDepth > 0.0f, trem = p.tremoloDepth > 0.0f;
    const bool needLfo = p.modActive || vib || trem;
    bool hasPan = false;
    for (const ModSlot& m : p.mod) hasPan = hasPan || (m.active() && m.dst == ModDst::Pan);
    const float keyTrack = fclamp((static_cast<float>(note_) - 60.0f) * (1.0f / 60.0f), -1.0f, 1.0f);
    for (int k = 0; k < 2; ++k) {
        lfo_[k].setShape(p.lfoShape[k]);
        lfo_[k].setRate(p.lfoRateHz[k]);
        lfo_[k].setDelay(p.lfoDelay[k]);
    }

    for (int i = 0; i < n && stage_ != Stage::Idle; ++i) {
        if (ctrl_ == 0) driftValue_ = drift_.tick(driftRs_);
        ctrl_ = (ctrl_ + 1) & (kControlCell - 1);

        // The voice's general pitch path: every pitch term is summed in semitones, interpolated
        // per sample where it moves, and only then converted to frequency.
        int cellPos = p.cellOffset + i + 1;
        if (cellPos > kControlCell) cellPos = kControlCell;
        const float bend = p.bendPrevSemitones + bendStep * static_cast<float>(cellPos);
        const float pressure = p.pressurePrev + pressureStep * static_cast<float>(cellPos);
        const float cents = driftValue_ * driftScale + var.tuneCents + unisonCents;

        // Envelopes advance first so the mod matrix can read them this sample.
        const float fenvNow = fenv_.next();
        const float ampEnv = aenv_.next();

        // LFOs: a per-voice LFO ticks here, a global one is interpolated across the cell.
        const float cellT = static_cast<float>(cellPos) * cellRecip;
        LfoFrame lf[2];
        for (int k = 0; k < 2; ++k) {
            if (p.lfoPerVoice[k]) {
                lf[k].c = lfo_[k].tick();
                lf[k].l = lf[k].r = lf[k].c;
                if (p.lfoStereo[k] != 0.0f) {
                    lf[k].l = lfo_[k].valueAt(-0.5f * p.lfoStereo[k]);
                    lf[k].r = lfo_[k].valueAt(0.5f * p.lfoStereo[k]);
                }
            } else if (needLfo) {
                lf[k].c = p.lfoPrev[k].c + (p.lfoCur[k].c - p.lfoPrev[k].c) * cellT;
                lf[k].l = p.lfoPrev[k].l + (p.lfoCur[k].l - p.lfoPrev[k].l) * cellT;
                lf[k].r = p.lfoPrev[k].r + (p.lfoCur[k].r - p.lfoPrev[k].r) * cellT;
            }
        }
        ModOutputs mo;
        if (p.modActive) {
            ModInputs in;
            for (int k = 0; k < 2; ++k) {
                in.lfo[k].c = lf[k].c;
                in.lfo[k].l = lf[k].l;
                in.lfo[k].r = lf[k].r;
                in.lfo[k].global = !p.lfoPerVoice[k];
            }
            in.filterEnv = fenvNow;
            in.ampEnv = ampEnv;
            in.velocity = velocity01_;
            in.modWheel = p.wheelPrev + (p.wheel - p.wheelPrev) * cellT;
            in.aftertouch = pressure;
            in.keyTrack = keyTrack;
            in.noteRandom = noteRandom_;
            ModMatrix::evaluate(p.mod, in, mo);
        }
        const float vibrato = vib ? p.vibratoDepth * lf[0].c : 0.0f;
        const float semis = static_cast<float>(note_ + 12 * p.osc1Octave) + glideOffset_ + bend + cents * 0.01f + (mo.pitch + vibrato);
        if (glideOffset_ != 0.0f) {
            glideOffset_ *= glideCoef;
            if (glideOffset_ < 1e-4f && glideOffset_ > -1e-4f) glideOffset_ = 0.0f;
        }
        lastSemis_ = semis;
        // Pitch and cutoff change only when something moves; the exp2 behind them is a pure function, so an unchanged
        // argument reuses the last result (the same bits).
        const float f1 = memoF1_.get(semis - 69.0f, [](float a) { return 440.0f * semitonesToRatio(a); });
        const float f2 = memoF2_.get(semis + static_cast<float>(p.osc2Coarse) + p.osc2Fine * 0.01f + mo.osc2Pitch - 69.0f,
                                     [](float a) { return 440.0f * semitonesToRatio(a); });

        float pw = p.osc1Pw, fmAmt = p.osc2Fm, ringAmt = p.osc2Ring, noiseAmt = p.noiseLevel, res = p.resonance;
        if (p.modActive) {
            pw = fclamp(pw + mo.pulseWidth, 0.05f, 0.95f);
            fmAmt = fclamp(fmAmt + mo.fm, 0.0f, 1.0f);
            ringAmt = fclamp(ringAmt + mo.ring, 0.0f, 1.0f);
            noiseAmt = fclamp(noiseAmt + mo.noise, 0.0f, 1.0f);
            res = fclamp(res + mo.resonance, 0.0f, 1.0f);
        }

        float fm = f1 * osc2_.fmFactor(fmAmt);
        if (fm < 0.0f) fm = 0.0f;
        bool wrapped = false;
        float wrapFrac = 0.0f;
        const float o1 = osc1_.tick(fm, pw, p.osc1Saw, p.osc1Pulse, p.osc1Sub, &wrapped, &wrapFrac);
        const float o2 = osc2_.tick(f2, p.osc2Wave, p.osc2Sync && wrapped, wrapFrac);
        const float nz = noise_.tick(p.noiseColor);   // always drawn and filtered, so levels never shift the stream and the pink filter is warm when noise rises
        const float mix = o1 + o2 * p.osc2Level + ringAmt * (o1 * o2) + nz * noiseAmt;

        // Cutoff: filter envelope, key tracking, velocity, aftertouch, the mod matrix and Pulse, all in octaves
        // around the knob, clamped by the ladder.
        const float pulseOct = p.pulseCutoffPrev + (p.pulseCutoff - p.pulseCutoffPrev) * cellT;
        const float octaves = constOctaves + p.cutoffBoostOct + p.filterEnv * 5.0f * fenvNow + pressure * p.aftertouchCutoff * 3.0f + (mo.cutoff + pulseOct);
        ladder_.set(baseCutoff * memoOct_.get(octaves, [](float a) { return fastExp2(a); }), res, p.filterDrive);
        const float filtered = ladder_.process(hp_.process(mix * kMixGain));

        if (stage_ == Stage::FadeOut) {
            if (--fadeLeft_ <= 0) { fadeGain_ = 0.0f; stage_ = Stage::Idle; }
            else fadeGain_ -= fadeStep_;
        }
        if (aenv_.idle()) stage_ = Stage::Idle;
        const float s = filtered * ampEnv * velGain * fadeGain_;
        const float tremolo = trem ? 1.0f - p.tremoloDepth * (0.5f - 0.5f * lf[0].c) : 1.0f;
        float outL = gainL, outR = gainR;
        if (hasPan) {
            // The pan law of the unison spread, per sample, with each channel's own LFO phase.
            const float pl = fclamp(pan_ + mo.panL, -1.0f, 1.0f), pr = fclamp(pan_ + mo.panR, -1.0f, 1.0f);
            outL = fastCos2Pi((pl + 1.0f) * 0.125f) * 1.41421356f * unisonGain_;
            outR = fastSin2Pi((pr + 1.0f) * 0.125f) * 1.41421356f * unisonGain_;
        }
        l[i] += s * outL * mo.ampL * tremolo;
        r[i] += s * outR * mo.ampR * tremolo;
    }
}

}  // namespace td
