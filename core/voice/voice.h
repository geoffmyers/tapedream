// A voice: oscillator section (osc 1 saw/pulse/sub, osc 2 with sync, FM and ring, noise), analog
// drift and per-voice variance, then a high-pass, the ladder filter (cutoff modulated per sample
// by the filter envelope, key tracking, velocity and aftertouch) and the amp envelope. The
// steal/stop de-click fade is a separate gain on top of the envelope. The interface the
// allocator and engine rely on is noteOn / noteOff / render / isIdle / startFadeOut.
#pragma once
#include <limits>
#include <cstdint>

#include "dsp/filters.h"
#include "dsp/rng.h"
#include "voice/envelope.h"
#include "voice/ladder.h"
#include "voice/lfo.h"
#include "voice/modmatrix.h"
#include "voice/oscillator.h"

namespace td {

// One LFO's value (centre, left, right) at a control tick.
struct LfoFrame {
    float c = 0.0f, l = 0.0f, r = 0.0f;
};

// Everything a voice reads per render call. The engine fills it once per control-grid tick from
// its smoothed values; voices never touch the parameter table. Defaults mirror params.yaml.
struct VoiceParams {
    std::uint32_t variation = 0;      // seed for variance, drift and noise
    std::uint64_t gridNow = 0;        // this grid tick's transport position: keys the random draws of a note starting now
    int osc1Octave = 0;
    float osc1Saw = 1.0f, osc1Pulse = 0.0f, osc1Pw = 0.5f, osc1Sub = 0.3f;
    OscWave osc2Wave = OscWave::Saw;
    float osc2Level = 0.5f;
    int osc2Coarse = 0;               // semitones
    float osc2Fine = 7.0f;            // cents
    bool osc2Sync = false;
    float osc2Fm = 0.0f, osc2Ring = 0.0f;
    float noiseLevel = 0.0f, noiseColor = 0.5f;
    float drift = 0.3f;               // effective drift 0..1 (Age/Dream applied by the engine)
    float voiceVariance = 0.5f;       // 0..1
    // Pitch modulation is interpolated linearly per sample across each 16-sample control cell,
    // from the previous tick's value to this tick's (no stair-steps, block-size independent).
    float bendPrevSemitones = 0.0f;   // pitch bend * bend range at the previous tick
    float bendSemitones = 0.0f;       // ... at this tick (reached at the end of the cell)
    // Channel pressure 0..1, interpolated across the cell the same way.
    float pressurePrev = 0.0f, pressure = 0.0f;
    // Filter (Hz, 0..1 amounts; filterEnv and the key/velocity/aftertouch amounts are in the units
    // of params.yaml). The cutoff is modulated per sample inside the voice.
    float hpf = 20.0f, cutoff = 2500.0f, resonance = 0.2f, filterDrive = 0.2f;
    float filterEnv = 0.3f, keyTrack = 0.5f, filterVelocity = 0.3f, aftertouchCutoff = 0.3f;
    // Envelope times in seconds, sustain 0..1.
    float fenvAttack = 0.01f, fenvDecay = 0.6f, fenvSustain = 0.4f, fenvRelease = 0.8f;
    float aenvAttack = 0.02f, aenvDecay = 0.5f, aenvSustain = 0.8f, aenvRelease = 1.2f;
    float ampVelocity = 0.5f;
    float glide = 0.001f;             // portamento time in seconds (the voice only glides if its note start asked for it)
    float unisonDetune = 12.0f;       // cents; a unison voice sits at +-unisonDetune * its position (-1..1)
    float unisonSpread = 0.6f;        // pan; a unison voice sits at +-unisonSpread * its position
    float cutoffBoostOct = 0.0f;      // mod wheel -> cutoff: octaves added to the per-sample cutoff exponent
    int cellOffset = 0;               // position of the call's first sample in the cell, 0..15

    // Modulation. The global LFOs' values (and the mod wheel, pulse cutoff) are interpolated per
    // sample from the previous tick's value to this tick's, like the bend; a per-voice LFO runs in
    // the voice from the settings below. Defaults leave every route off.
    ModSlot mod[kModSlots];
    bool modActive = false;           // at least one slot routes something
    float vibratoDepth = 0.0f;        // mod wheel -> vibrato: semitones of LFO 1 pitch modulation
    float tremoloDepth = 0.0f;        // mod wheel -> tremolo: LFO 1 amplitude depth
    float wheelPrev = 0.0f, wheel = 0.0f;
    LfoFrame lfoPrev[2], lfoCur[2];
    LfoShape lfoShape[2] = {LfoShape::Triangle, LfoShape::Triangle};
    float lfoRateHz[2] = {0.5f, 0.12f};
    float lfoDelay[2] = {0.0f, 0.0f};
    float lfoStereo[2] = {0.0f, 0.0f};   // L/R phase difference in cycles (0..0.5)
    bool lfoPerVoice[2] = {false, false};
    float pulseCutoffPrev = 0.0f, pulseCutoff = 0.0f;   // Pulse: octaves added to the cutoff on open steps
};

// Per-note offsets drawn from hash64(note key, kVoiceVariance, k). `forKey` is the
// full-strength set (max +-6 cents, +-8 % cutoff, +-10 % envelope times); scaled() applies
// the voice_variance amount.
struct VoiceVariance {
    float tuneCents = 0.0f, cutoffMul = 1.0f, envTimeMul = 1.0f;

    // From a note's key (see Voice): a pure function of (variation, note-on position, note), not of the voice slot.
    static VoiceVariance forKey(std::uint64_t key);
    static VoiceVariance forVoice(std::uint32_t variation, int voice) { return forKey(hash64(variation, streams::kVoiceNoteKey, static_cast<std::uint64_t>(voice))); }
    VoiceVariance scaled(float amount) const {
        return {tuneCents * amount, 1.0f + (cutoffMul - 1.0f) * amount, 1.0f + (envTimeMul - 1.0f) * amount};
    }
};

class Voice {
public:
    static constexpr float kDriftRateHz = 0.15f;
    static constexpr float kDriftCents = 25.0f;
    static constexpr int kControlCell = 16;   // voice-local cell for the drift draw

    // `index` is the voice's slot (0..7); it selects the random streams.
    void prepare(double sampleRate, int index = 0);
    void reset();

    // velocity is 0..127. With `glide` the pitch starts at the voice's previous note (if it has
    // one) and approaches the new note exponentially over VoiceParams::glide seconds.
    void noteOn(int note, float velocity, bool glide = false);
    // Changes the note without retriggering the envelopes (mono legato), gliding from the
    // pitch the voice has right now.
    void legatoNote(int note);
    // Position -1..1 in a unison stack and the stack's level scale; (0, 1) outside unison.
    void setUnison(bool on, float position, float gain) {
        unison_ = on;
        unisonPos_ = position;
        unisonGain_ = gain;
    }
    // Pan (-1..1) used at the last render: unison spread, centred (0) in poly and mono.
    float pan() const { return pan_; }
    void noteOff();                  // gates both envelopes into release (no-op unless the voice is playing, so also while fading out); idle once the amp envelope ends
    void startFadeOut(float ms);     // linear fade to silence in `ms` on top of the envelope; shortens a fade in progress, never lengthens it

    // Adds `n` samples to l and r (additive). `p` is constant for the whole call.
    void render(float* l, float* r, int n, const VoiceParams& p);

    // Pitch (semitones, MIDI scale) used for the last rendered sample; for tests and meters.
    float lastPitchSemitones() const { return lastSemis_; }

    bool isIdle() const { return stage_ == Stage::Idle; }
    // Samples left until a fade-out reaches silence; 0 when not fading out.
    int fadeSamplesLeft() const { return stage_ == Stage::FadeOut ? fadeLeft_ : 0; }

private:
    enum class Stage : uint8_t { Idle, Playing, FadeOut };
    // Keys every random draw of the note starting now: (variation, grid position, note, unison rank).
    void startNoteRandom(const VoiceParams& p);

    Stage stage_ = Stage::Idle;
    float sampleRate_ = 48000.0f;
    int index_ = 0;
    int note_ = 69;
    float velocity01_ = 0.0f;
    float fadeGain_ = 1.0f, fadeStep_ = 0.0f;
    int fadeLeft_ = 0;
    float glideOffset_ = 0.0f;   // semitones above the note, decays to 0 while glide runs
    bool hasPrev_ = false;       // the voice has played a note since reset
    bool unison_ = false;
    float unisonPos_ = 0.0f, unisonGain_ = 1.0f, pan_ = 0.0f;

    Envelope aenv_, fenv_;
    OnePoleHP hp_;
    // One-entry cache of a pure float function: the last argument and its result.
    struct Memo {
        float key = std::numeric_limits<float>::quiet_NaN(), value = 0.0f;
        template <class F>
        float get(float k, F f) { if (k != key) { key = k; value = f(k); } return value; }
    };
    Memo memoF1_, memoF2_, memoOct_;
    Ladder ladder_;
    float lastHpf_ = -1.0f;

    Lfo lfo_[2];
    int noteCount_ = 0;          // notes started since reset; selects the per-note random draws
    bool retrigger_ = false;     // a note started: the LFOs and note_random take their per-note values
    float noteRandom_ = 0.0f;
    Osc1Section osc1_;
    Osc2Section osc2_;
    NoiseSource noise_;
    RandomStream driftRs_;
    SmoothRandom drift_;
    VoiceVariance varUnit_;
    int ctrl_ = 0;               // voice-local sample count modulo kControlCell
    float driftValue_ = 0.0f;    // -1..1, redrawn each cell
    float lastSemis_ = 69.0f;
};

}  // namespace td
