// The Tapedream engine: one deterministic, block-size-independent synth + tape processor.
//
// Time model: the engine counts absolute samples. Control-rate work (event application,
// parameter smoother targets, later modulation and random draws) happens only on a 16-sample
// grid aligned to that counter (counter % 16 == 0), so the output does not depend on the host's
// block size. An event whose absolute time is T (block start + offset) applies at the first grid
// tick >= T (ceil); events within one tick apply in arrival order.
#pragma once
#include <array>
#include <cstdint>

#include "dsp/smoother.h"
#include "fx/chorus.h"
#include "fx/echo.h"
#include "fx/noisefloor.h"
#include "fx/output.h"
#include "fx/pulse.h"
#include "fx/reverb.h"
#include "fx/tape.h"
#include "fx/tapestop.h"
#include "fx/tracking.h"
#include "generated/params.h"
#include "macros.h"
#include "voice/allocator.h"
#include "voice/lfo.h"
#include "voice/modmatrix.h"

namespace td {

enum class EventType : uint8_t { NoteOn, NoteOff, PitchBend, ControlChange, ChannelPressure, AllNotesOff };

// NoteOn: data1 note, data2 velocity (0 = NoteOff). NoteOff: data1 note.
// PitchBend: value -1..1. ControlChange: data1 cc, data2 value. ChannelPressure: value 0..1.
struct Event {
    int offset;          // samples from the start of the process() block; clamped into [0, numFrames)
    EventType type;
    uint8_t channel;
    uint8_t data1;
    uint8_t data2;
    float value;
};

// Overflow policy shared by the engine queue and the C API queue. Returns the drop class of an
// event: 0 bend/pressure, 1 CC other than 64/120/123, 2 NoteOn, 3 never dropped (NoteOff, CC64,
// CC120, CC123, AllNotesOff). On overflow the oldest event of the lowest class is dropped.
inline int overflowDropClass(const Event& e) {
    switch (e.type) {
        case EventType::PitchBend:
        case EventType::ChannelPressure: return 0;
        case EventType::ControlChange: return (e.data1 == 64 || e.data1 == 120 || e.data1 == 123) ? 3 : 1;
        case EventType::NoteOn: return e.data2 == 0 ? 3 : 2;
        default: return 3;
    }
}

struct Transport {
    bool playing = false;
    double positionSamples = 0.0;
    double bpm = 120.0;
};

struct Meters {
    float peakL = 0.0f, peakR = 0.0f;   // peak of the last process() call
    int activeVoices = 0;
    float tapeSpeed = 1.0f;             // the tape's playback speed ratio (1 = neutral)
    float wowNow = 0.0f;
    float dropoutNow = 0.0f;
    float trackingErrorNow = 0.0f;
};

class Engine {
public:
    static constexpr int kGrid = 16;
    static constexpr int kMaxVoices = VoiceAllocator::kMaxVoices;
    static constexpr int kEventQueue = 2048;

    Engine();

    // The only place that allocates (not real-time safe); callable repeatedly (changes the sample rate,
    // resets voices and timing, keeps parameter values). A rate outside 44.1 to 96 kHz (or not a number) is brought
    // into that range; sampleRate() reports the rate the engine really runs at.
    void prepare(double sampleRate, int maxBlockSize);
    // Clears all signal state (voices, queued events, sample counter, meters, smoothers snap to
    // their targets). Parameter values are settings and are kept. Keeps allocation.
    void reset();

    // Clamps to the parameter range; takes effect (smoothed) at the next grid tick.
    void setParam(ParamId id, float plain);
    float getParam(ParamId id) const { return target_[static_cast<int>(id)]; }
    // The smoothed value the DSP uses right now (equals getParam once settled).
    float smoothedParam(ParamId id) const { return smoothers_[static_cast<int>(id)].current(); }

    // The host's transport for the next process() call (position = the first sample of that block).
    // Randomness is keyed to the song position: at the start of a process() call that follows a
    // stopped-to-playing edge, or a position jump of more than one grid step while playing (a host
    // that repeats one position every block is treated as not tracking it), the sample counter is set
    // to the position (rounded, floored to the 16-sample grid) and every random process is re-keyed
    // there. If the edge is a stopped-to-playing one and nothing is sounding (no voice, signal below
    // -110 dBFS, plus the chorus' own hiss, for the last 100 ms) the whole engine is reset to a fresh deck at that position, so a
    // bounce from a stop is bit-identical whatever played before. Any other re-key (a loop wrap, a
    // jump while sounding, a Variation change) fades the new random trajectories in over 2 s.
    // A page that is always "playing" from load never jumps; a Variation change re-keys at the
    // current counter.
    // A position that is not a finite number of samples at or after zero (NaN, infinity, negative, beyond 2^52) is
    // taken as 0 (or the largest exact one), so a broken host cannot push the sample counter into undefined territory.
    void setTransport(const Transport& t);
    const Transport& transport() const { return transport_; }

    // Writes (does not accumulate) numFrames samples. Events must have non-decreasing offsets.
    // Real-time safe: no allocation, locks or I/O.
    void process(float* left, float* right, int numFrames, const Event* events, int numEvents);

    // Effective (Age/Dream/mod-wheel applied) values as of the last grid tick; what the DSP reads.
    const EffectiveParams& effective() const { return eff_; }

    // Test only: replaces the tape stages with a pure delay of the same centre length.
    void setTapeBypassForTest(bool b) { tape_.setBypassForTest(b); }
    void setTrackingBypassForTest(bool b) { tracking_.setBypassForTest(b); }
    // Test only: the next process() call ends with a non-finite sample in its output, as if some stage had blown up
    // (exercises the last-line guard).
    // Test only: process() stops setting flush-to-zero and the calling thread's flag is cleared, so a test can see
    // whether the DSP's own flushing keeps denormals out of the feedback paths (what the WASM build relies on).
    void disableFlushToZeroForTest();
    void poisonNextBlockForTest() { poisonNext_ = true; }
    // Diagnostics: buzz bursts started by the tracking stage since reset, and the tape stop's speed ratio.
    long trackingBurstCount() const { return tracking_.burstCount(); }
    float tapeStopSpeed() const { return tapeStop_.speed(); }

    // Diagnostics: the global LFO k (0 or 1) at the last grid tick (centre value), and the mod
    // matrix's global `wow` contribution at that tick (what is added to the tape's wow).
    float globalLfoValue(int k) const { return voiceParams_.lfoCur[k & 1].c; }
    float modWow() const { return modWow_; }

    const Meters& meters() const { return meters_; }
    // Diagnostic: how many note starts the voices performed since reset (a note never starts twice).
    int voiceNoteStarts() const { return voices_.noteStartCount(); }
    uint64_t sampleCounter() const { return counter_; }
    double sampleRate() const { return sampleRate_; }
    int maxBlockSize() const { return maxBlock_; }

private:
    struct Pending { uint64_t time; Event event; };

    void tick();
    void applyEvent(const Event& e);
    void pushPending(uint64_t time, const Event& e);
    void stepSmoothers(int n);
    // Sets a parameter from inside a grid tick: the smoother target moves immediately.
    void setParamNow(ParamId id, float plain);
    // Computes eff_ from the smoothed raw values, then assembles the voice parameters from it.
    // `blockPos`: the index of the grid tick's first sample within the current process() block
    // (the transport position is that of the block start).
    void buildVoiceParams(int blockPos);
    // Detects a transport edge or jump at the start of process() and moves the counter there.
    void alignToTransport(int numFrames);
    // Re-keys every random process to the current counter while sound may be passing through (a loop wrap,
    // a jump, a Variation change): the old random trajectories keep running and the new ones fade in over 2 s.
    void reseedRandom(std::uint32_t variation);
    // Clears all audio and random state and keys it at `counter` (see the definition).
    void resetState(std::uint64_t counter, bool releaseMomentary);

    double sampleRate_ = 48000.0;
    int maxBlock_ = 512;
    uint64_t counter_ = 0;

    std::array<float, kNumParams> target_{};
    std::array<LinearSmoother, kNumParams> smoothers_{};
    std::array<bool, kNumParams> dirty_{};

    std::array<Pending, kEventQueue> queue_{};
    int qHead_ = 0, qCount_ = 0;

    VoiceAllocator voices_;
    // Signal chain after the voices: pulse -> chorus -> echo -> reverb ("on the record")
    // -> tape -> tracking errors -> tape stop -> noise floor -> output stage.
    EnsembleChorus chorus_;
    Echo echo_;
    AmbientReverb reverb_;
    TapeMachine tape_;
    TrackingErrors tracking_;
    TapeStop tapeStop_;
    NoiseFloor noise_;
    OutputStage output_;
    // Values captured on the grid tick and held for the whole 16-sample cell (block independence).
    float cellSpeed_ = 1.0f, cellGainDb_ = -6.0f, cellWidth_ = 1.0f, cellQuietThr_ = 3.1623e-6f;
    bool cellNotes_ = false;
    std::uint32_t lastVariation_ = 0;
    VoiceParams voiceParams_;
    Lfo lfoGlobal_[2];                  // the two global LFOs, one tick per grid step
    bool restartLfoDelay_ = false;      // a note started with no voice sounding: global LFO delays restart
    PulseGate pulse_;
    // Pulse timing: beat position of the current cell's first sample and beats per sample. Free-runs
    // from freeBeat_ while the transport is stopped (grid-aligned, so block size never matters).
    double freeBeat_ = 0.0, cellBeat0_ = 0.0, cellBeatPerSample_ = 0.0, cellBpm_ = 120.0;
    float modWow_ = 0.0f;
    LinearSmoother bendSmoother_;   // pitch-bend value (-1..1), 5 ms
    LinearSmoother pressureSmoother_;   // channel pressure 0..1, 5 ms
    Transport transport_;
    bool playingPrev_ = false, reseedPending_ = false;
    bool poisonNext_ = false, ftz_ = true;
    long quietRun_ = 1L << 30;   // consecutive samples the signal after the tape has stayed below -110 dBFS
    double posPrev_ = 0.0, expectedPos_ = 0.0;
    Meters meters_;
    LinearSmoother wheelSmoother_;   // mod wheel 0..1, 5 ms
    EffectiveParams eff_{};
    float rawScratch_[kNumParams] = {};
};

}  // namespace td
