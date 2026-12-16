#include "tapedream/engine.h"

#include <cmath>
#include <limits>

#include "dsp/math.h"

#if defined(__SSE__)
#include <xmmintrin.h>
#endif

namespace td {

// Every per-grid-step stage must agree with the engine's grid, or output would depend on the host block size.
static_assert(Voice::kControlCell == Engine::kGrid, "voice control cell must equal the engine grid");
static_assert(PulseGate::kGrid == Engine::kGrid, "pulse grid must equal the engine grid");
static_assert(TapeStop::kGrid == Engine::kGrid, "tape stop grid must equal the engine grid");

namespace {

// Flush denormals to zero (and treat them as zero) for the calling thread, so feedback paths
// added by later tasks never hit slow denormal arithmetic. Bit-exactness with the WASM build is
// kept by the DC-offset-free state variables there.
void enableFlushToZero() {
#if defined(__SSE__)
    _mm_setcsr(_mm_getcsr() | 0x8040u);   // FTZ | DAZ
#elif defined(__aarch64__)
    unsigned long long fpcr;
    asm volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr |= (1ull << 24);                  // FZ
    asm volatile("msr fpcr, %0" : : "r"(fpcr));
#endif
}

void clearFlushToZero() {
#if defined(__SSE__)
    _mm_setcsr(_mm_getcsr() & ~0x8040u);
#elif defined(__aarch64__)
    unsigned long long fpcr;
    asm volatile("mrs %0, fpcr" : "=r"(fpcr));
    fpcr &= ~(1ull << 24);
    asm volatile("msr fpcr, %0" : : "r"(fpcr));
#endif
}

}  // namespace

void Engine::disableFlushToZeroForTest() {
    ftz_ = false;
    clearFlushToZero();
}

Engine::Engine() {
    for (int i = 0; i < kNumParams; ++i) { target_[i] = kParamInfo[i].def; smoothers_[i].snap(kParamInfo[i].def); }
    prepare(48000.0, 512);
}

namespace {

// The engine runs at 44.1, 48, 88.2 or 96 kHz. Anything else (a Bluetooth headset at 16 or 24 kHz, a 192 kHz
// interface, NaN, zero) is brought into that range, so the delay lines stay sized for a rate the DSP is tuned
// for and the output stays finite. The sound is then at the wrong pitch, which is the lesser evil: the hosts
// pick a supported rate themselves (the web page re-creates its context at 48 kHz).
double supportedRate(double sr) {
    if (!(sr > 0.0)) return 48000.0;   // NaN, zero, negative
    if (sr < 44100.0) return 44100.0;
    if (sr > 96000.0) return 96000.0;
    return sr;
}

float sanitiseUnit(float v, float lo) {
    if (!(v == v)) return 0.0f;   // NaN
    return v < lo ? lo : (v > 1.0f ? 1.0f : v);
}

}  // namespace

void Engine::prepare(double sampleRate, int maxBlockSize) {
    sampleRate = supportedRate(sampleRate);
    sampleRate_ = sampleRate;
    maxBlock_ = maxBlockSize;
    voices_.prepare(sampleRate);
    tape_.prepare(static_cast<float>(sampleRate), maxBlockSize);
    tracking_.prepare(static_cast<float>(sampleRate));
    tapeStop_.prepare(static_cast<float>(sampleRate));
    noise_.prepare(static_cast<float>(sampleRate));
    chorus_.prepare(static_cast<float>(sampleRate));
    echo_.prepare(static_cast<float>(sampleRate));
    reverb_.prepare(static_cast<float>(sampleRate));
    output_.prepare(static_cast<float>(sampleRate));
    for (Lfo& l : lfoGlobal_) l.prepare(static_cast<float>(sampleRate), kGrid);
    pulse_.prepare(static_cast<float>(sampleRate));
    reset();
}

void Engine::reset() {
    qHead_ = qCount_ = 0;
    playingPrev_ = false;     // the next playing block is a stopped-to-playing edge
    reseedPending_ = false;
    resetState(0, true);
}

// Everything a brand-new engine prepared and started at song position `counter` would have: all audio and
// random state cleared, every random process keyed at that position. Parameter values are kept; the held
// momentary buttons are released only when `releaseMomentary`. The event queue and transport edge state are
// the caller's business.
void Engine::resetState(std::uint64_t counter, bool releaseMomentary) {
    counter_ = counter;
    quietRun_ = 1L << 30;   // an engine with nothing in it is silent
    const std::uint64_t grid = counter / static_cast<std::uint64_t>(kGrid);
    const bool pedal = !releaseMomentary && voices_.sustainHeld();   // a held pedal is an input, like the wheel
    voices_.reset();
    if (pedal) voices_.setSustain(true);
    lastVariation_ = static_cast<std::uint32_t>(target_[static_cast<int>(ParamId::variation)]);
    tape_.reseed(lastVariation_, grid);
    tape_.reset();
    tracking_.reseed(lastVariation_, grid);
    tracking_.reset();
    tapeStop_.reset();
    noise_.reseed(lastVariation_, grid);
    noise_.reset();
    chorus_.reseed(lastVariation_, grid);
    chorus_.reset();
    echo_.reseed(lastVariation_, grid);
    echo_.reset();
    reverb_.reset();
    output_.reset();
    lfoGlobal_[0].reset();
    lfoGlobal_[1].reset();
    lfoGlobal_[0].seed(lastVariation_, streams::kGlobalLfo1, grid);
    lfoGlobal_[1].seed(lastVariation_, streams::kGlobalLfo2, grid);
    restartLfoDelay_ = false;
    pulse_.reset();
    freeBeat_ = cellBeat0_ = cellBeatPerSample_ = 0.0;
    cellBpm_ = 120.0;
    modWow_ = 0.0f;
    voiceParams_.lfoPrev[0] = voiceParams_.lfoPrev[1] = voiceParams_.lfoCur[0] = voiceParams_.lfoCur[1] = LfoFrame{};
    // The held controllers (mod wheel, bend, pressure) are inputs, not state: a re-start in the middle of a session keeps them.
    const float wheel = releaseMomentary ? 0.0f : wheelSmoother_.target();
    const float bend = releaseMomentary ? 0.0f : bendSmoother_.target();
    const float pressure = releaseMomentary ? 0.0f : pressureSmoother_.target();
    voiceParams_.wheelPrev = voiceParams_.wheel = wheel;
    voiceParams_.pulseCutoffPrev = voiceParams_.pulseCutoff = 0.0f;
    cellSpeed_ = 1.0f;
    cellNotes_ = false;
    meters_ = Meters{};
    wheelSmoother_.setTime(5.0f, static_cast<float>(sampleRate_));
    wheelSmoother_.snap(wheel);
    voiceParams_.bendPrevSemitones = voiceParams_.bendSemitones = 0.0f;   // recomputed on the next tick
    voiceParams_.pressurePrev = voiceParams_.pressure = pressure;
    pressureSmoother_.setTime(5.0f, static_cast<float>(sampleRate_));
    pressureSmoother_.snap(pressure);
    bendSmoother_.setTime(5.0f, static_cast<float>(sampleRate_));
    bendSmoother_.snap(bend);
    for (int i = 0; i < kNumParams; ++i) {
        const ParamInfo& p = kParamInfo[i];
        if (p.momentary && releaseMomentary) target_[i] = p.def;   // a reset never starts with a held Tape Stop or Freeze
        const bool smooth = p.type == ParamType::Float && p.smoothingMs > 0.0f;
        smoothers_[i].setTime(smooth ? p.smoothingMs : 0.0f, static_cast<float>(sampleRate_));
        smoothers_[i].snap(target_[i]);
        dirty_[i] = false;
    }
}

void Engine::setTransport(const Transport& t) {
    constexpr double kMaxPosition = 4503599627370496.0;   // 2^52: every integer is exact below this
    transport_ = t;
    if (!(transport_.positionSamples >= 0.0)) transport_.positionSamples = 0.0;   // NaN, negative, -infinity
    else if (transport_.positionSamples > kMaxPosition) transport_.positionSamples = kMaxPosition;
}

void Engine::setParam(ParamId id, float plain) {
    const int i = static_cast<int>(id);
    if (i < 0 || i >= kNumParams) return;
    target_[i] = clampPlain(id, plain);
    dirty_[i] = true;
}

void Engine::setParamNow(ParamId id, float plain) {
    const int i = static_cast<int>(id);
    target_[i] = clampPlain(id, plain);
    smoothers_[i].setTarget(target_[i]);
}

void Engine::pushPending(uint64_t time, const Event& e) {
    if (qCount_ == kEventQueue) {
        // Drop the oldest event of the lowest drop class; never a note-off, CC64/120/123.
        int victim = -1, victimClass = 3;
        for (int k = 0; k < qCount_; ++k) {
            const int c = overflowDropClass(queue_[(qHead_ + k) % kEventQueue].event);
            if (c < victimClass) { victim = k; victimClass = c; }
        }
        if (victim < 0) {
            if (overflowDropClass(e) < 3) return;   // drop the newcomer
            victim = 0;                              // 2048 critical events in a row: unreachable in practice
        }
        for (int k = victim; k + 1 < qCount_; ++k)
            queue_[(qHead_ + k) % kEventQueue] = queue_[(qHead_ + k + 1) % kEventQueue];
        --qCount_;
    }
    queue_[(qHead_ + qCount_) % kEventQueue] = Pending{time, e};
    ++qCount_;
}

void Engine::applyEvent(const Event& e) {
    switch (e.type) {
        case EventType::NoteOn:
            if (e.data2 == 0) { voices_.noteOff(e.data1); break; }
            if (voices_.activeVoices() == 0) restartLfoDelay_ = true;
            voices_.noteOn(e.data1, static_cast<float>(e.data2));
            break;
        case EventType::NoteOff: voices_.noteOff(e.data1); break;
        case EventType::PitchBend: bendSmoother_.setTarget(sanitiseUnit(e.value, -1.0f)); break;
        case EventType::ChannelPressure: pressureSmoother_.setTarget(sanitiseUnit(e.value, 0.0f)); break;
        case EventType::AllNotesOff: voices_.allNotesOff(); break;
        case EventType::ControlChange:
            switch (e.data1) {
                case 1: wheelSmoother_.setTarget(static_cast<float>(e.data2) / 127.0f); break;
                case 64: voices_.setSustain(e.data2 >= 64); break;
                case 120: voices_.allSoundOff(); break;
                case 123: voices_.allNotesOff(); break;
                case 82: {   // tracking: 0 -> -1, 64 -> 0, 127 -> +1
                    const float v = static_cast<float>(e.data2);
                    setParamNow(ParamId::tracking, v < 64.0f ? (v - 64.0f) / 64.0f : (v - 64.0f) / 63.0f);
                    break;
                }
                case 83: setParamNow(ParamId::age, static_cast<float>(e.data2) / 127.0f); break;
                case 84: setParamNow(ParamId::dream, static_cast<float>(e.data2) / 127.0f); break;
                case 80: setParamNow(ParamId::tape_stop, e.data2 >= 64 ? 1.0f : 0.0f); break;      // momentary; the tape stop
                case 81: setParamNow(ParamId::reverb_freeze, e.data2 >= 64 ? 1.0f : 0.0f); break;  // momentary; the reverb freeze
                default: break;
            }
            break;
    }
}

void Engine::tick() {
    for (int i = 0; i < kNumParams; ++i) {
        if (!dirty_[i]) continue;
        dirty_[i] = false;
        smoothers_[i].setTarget(target_[i]);
    }
    voices_.setMode(static_cast<VoiceAllocator::Mode>(static_cast<int>(target_[static_cast<int>(ParamId::poly_mode)])));
    voices_.setGlide(target_[static_cast<int>(ParamId::glide)]);
    while (qCount_ > 0 && queue_[qHead_].time <= counter_) {
        applyEvent(queue_[qHead_].event);
        qHead_ = (qHead_ + 1) % kEventQueue;
        --qCount_;
    }
}

void Engine::stepSmoothers(int n) {
    for (auto& sm : smoothers_)
        for (int k = 0; k < n && sm.active(); ++k) sm.next();
    for (int k = 0; k < n && bendSmoother_.active(); ++k) bendSmoother_.next();
    for (int k = 0; k < n && wheelSmoother_.active(); ++k) wheelSmoother_.next();
    for (int k = 0; k < n && pressureSmoother_.active(); ++k) pressureSmoother_.next();
}

namespace {

constexpr ParamId kModSrcIds[kModSlots] = {ParamId::mod1_src, ParamId::mod2_src, ParamId::mod3_src,
                                           ParamId::mod4_src, ParamId::mod5_src, ParamId::mod6_src};
constexpr ParamId kModDstIds[kModSlots] = {ParamId::mod1_dst, ParamId::mod2_dst, ParamId::mod3_dst,
                                           ParamId::mod4_dst, ParamId::mod5_dst, ParamId::mod6_dst};
constexpr ParamId kModAmountIds[kModSlots] = {ParamId::mod1_amount, ParamId::mod2_amount, ParamId::mod3_amount,
                                              ParamId::mod4_amount, ParamId::mod5_amount, ParamId::mod6_amount};
constexpr ParamId kLfoShapeIds[2] = {ParamId::lfo1_shape, ParamId::lfo2_shape};
constexpr ParamId kLfoRateIds[2] = {ParamId::lfo1_rate, ParamId::lfo2_rate};
constexpr ParamId kLfoSyncIds[2] = {ParamId::lfo1_sync, ParamId::lfo2_sync};
constexpr ParamId kLfoDelayIds[2] = {ParamId::lfo1_delay, ParamId::lfo2_delay};
constexpr ParamId kLfoModeIds[2] = {ParamId::lfo1_mode, ParamId::lfo2_mode};
constexpr ParamId kLfoStereoIds[2] = {ParamId::lfo1_stereo, ParamId::lfo2_stereo};

// The tape wow total (wow + wheel + matrix) the matrix may fill up to.
constexpr float kWowMatrixCeiling = 1.5f;

}  // namespace

void Engine::buildVoiceParams(int blockPos) {
    for (int i = 0; i < kNumParams; ++i) rawScratch_[i] = smoothers_[i].current();
    computeEffective(rawScratch_, wheelSmoother_.current(), eff_);
    auto v = [this](ParamId id) { return eff_.values[static_cast<int>(id)]; };
    VoiceParams& p = voiceParams_;
    p.variation = static_cast<std::uint32_t>(v(ParamId::variation));
    p.gridNow = counter_ / static_cast<std::uint64_t>(kGrid);
    p.osc1Octave = static_cast<int>(v(ParamId::osc1_octave));
    p.osc1Saw = v(ParamId::osc1_saw);
    p.osc1Pulse = v(ParamId::osc1_pulse);
    p.osc1Pw = v(ParamId::osc1_pw);
    p.osc1Sub = v(ParamId::osc1_sub);
    p.osc2Wave = static_cast<OscWave>(static_cast<int>(v(ParamId::osc2_wave)));
    p.osc2Level = v(ParamId::osc2_level);
    p.osc2Coarse = static_cast<int>(v(ParamId::osc2_coarse));
    p.osc2Fine = v(ParamId::osc2_fine);
    p.osc2Sync = v(ParamId::osc2_sync) >= 0.5f;
    p.osc2Fm = v(ParamId::osc2_fm);
    p.osc2Ring = v(ParamId::osc2_ring);
    p.noiseLevel = v(ParamId::noise_level);
    p.noiseColor = v(ParamId::noise_color);
    p.drift = v(ParamId::drift);
    p.voiceVariance = v(ParamId::voice_variance);
    p.hpf = v(ParamId::hpf);
    p.cutoff = v(ParamId::cutoff);
    p.resonance = v(ParamId::resonance);
    p.filterDrive = v(ParamId::filter_drive);
    p.filterEnv = v(ParamId::filter_env);
    p.keyTrack = v(ParamId::key_track);
    p.filterVelocity = v(ParamId::filter_velocity);
    p.aftertouchCutoff = v(ParamId::aftertouch_cutoff);
    p.fenvAttack = v(ParamId::fenv_attack);
    p.fenvDecay = v(ParamId::fenv_decay);
    p.fenvSustain = v(ParamId::fenv_sustain);
    p.fenvRelease = v(ParamId::fenv_release);
    p.aenvAttack = v(ParamId::aenv_attack);
    p.aenvDecay = v(ParamId::aenv_decay);
    p.aenvSustain = v(ParamId::aenv_sustain);
    p.aenvRelease = v(ParamId::aenv_release);
    p.ampVelocity = v(ParamId::amp_velocity);
    p.pressurePrev = p.pressure;
    p.pressure = pressureSmoother_.current();
    p.bendPrevSemitones = p.bendSemitones;
    p.bendSemitones = bendSmoother_.current() * v(ParamId::bend_range);
    p.cutoffBoostOct = eff_.cutoffBoostOct;
    p.glide = v(ParamId::glide);
    p.unisonDetune = v(ParamId::unison_detune);
    p.unisonSpread = v(ParamId::unison_spread);

    // Transport: tempo for synced LFOs and Pulse, and the beat position of this cell.
    double bpm = transport_.bpm;
    if (!(bpm >= 20.0)) bpm = 120.0;
    if (bpm > 999.0) bpm = 999.0;
    cellBpm_ = bpm;
    cellBeatPerSample_ = bpm / (60.0 * sampleRate_);
    cellBeat0_ = transport_.playing ? (transport_.positionSamples + static_cast<double>(blockPos)) * cellBeatPerSample_ : freeBeat_;
    freeBeat_ = cellBeat0_ + static_cast<double>(kGrid) * cellBeatPerSample_;

    // LFOs: the global ones tick here, once per grid step; a voice interpolates prev -> cur.
    auto idx = [&v](ParamId id) { return static_cast<int>(v(id) + 0.5f); };
    if (p.variation != lastVariation_ || reseedPending_) {
        lastVariation_ = p.variation;
        reseedPending_ = false;
        reseedRandom(p.variation);
    }
    ModInputs globalIn;
    for (int k = 0; k < 2; ++k) {
        const int sync = idx(kLfoSyncIds[k]);
        p.lfoShape[k] = static_cast<LfoShape>(idx(kLfoShapeIds[k]));
        p.lfoRateHz[k] = sync > 0 ? syncRateHz(sync, static_cast<float>(bpm)) : v(kLfoRateIds[k]);
        p.lfoDelay[k] = v(kLfoDelayIds[k]);
        p.lfoPerVoice[k] = idx(kLfoModeIds[k]) == 1;
        p.lfoStereo[k] = v(kLfoStereoIds[k]) * (1.0f / 360.0f);
        Lfo& lfo = lfoGlobal_[k];
        lfo.setShape(p.lfoShape[k]);
        lfo.setRate(p.lfoRateHz[k]);
        lfo.setDelay(p.lfoDelay[k]);
        if (restartLfoDelay_) lfo.restartDelay();
        p.lfoPrev[k] = p.lfoCur[k];
        LfoFrame f;
        f.c = lfo.tick();
        f.l = f.r = f.c;
        if (p.lfoStereo[k] != 0.0f) {
            f.l = lfo.valueAt(-0.5f * p.lfoStereo[k]);
            f.r = lfo.valueAt(0.5f * p.lfoStereo[k]);
        }
        p.lfoCur[k] = f;
        globalIn.lfo[k].c = f.c;
        globalIn.lfo[k].l = f.l;
        globalIn.lfo[k].r = f.r;
        globalIn.lfo[k].global = !p.lfoPerVoice[k];
    }
    restartLfoDelay_ = false;

    // Mod matrix slots, mod wheel, and the global (wow) destination.
    p.modActive = false;
    for (int i = 0; i < kModSlots; ++i) {
        p.mod[i].src = static_cast<ModSrc>(idx(kModSrcIds[i]));
        p.mod[i].dst = static_cast<ModDst>(idx(kModDstIds[i]));
        p.mod[i].amount = v(kModAmountIds[i]);
        p.modActive = p.modActive || p.mod[i].active();
    }
    p.wheelPrev = p.wheel;
    p.wheel = wheelSmoother_.current();
    p.vibratoDepth = eff_.vibratoDepth;
    p.tremoloDepth = eff_.tremoloDepth;
    modWow_ = 0.0f;
    if (p.modActive) {
        globalIn.modWheel = p.wheel;
        globalIn.aftertouch = p.pressure;
        ModOutputs go;
        ModMatrix::evaluate(p.mod, globalIn, go);
        // The matrix fills the tape's wow only up to the ceiling (what the wow knob and wheel already use counts).
        const float room = kWowMatrixCeiling - (v(ParamId::tape_wow) + eff_.extraWow);
        modWow_ = go.wow > room ? (room > 0.0f ? room : 0.0f) : go.wow;
        if (modWow_ < -v(ParamId::tape_wow)) modWow_ = -v(ParamId::tape_wow);
    }

    // Pulse: gate settings, and the cutoff offset the voices interpolate towards.
    pulse_.setParams(v(ParamId::pulse_on) >= 0.5f, idx(ParamId::pulse_rate), static_cast<std::uint32_t>(v(ParamId::pulse_pattern) + 0.5f),
                     v(ParamId::pulse_depth), v(ParamId::pulse_smooth), v(ParamId::pulse_swing), v(ParamId::pulse_cutoff));
    pulse_.update(freeBeat_, bpm);
    p.pulseCutoffPrev = p.pulseCutoff;
    p.pulseCutoff = pulse_.cutoffModOct();

    ChorusParams cp;
    cp.mode = idx(ParamId::chorus_mode);
    cp.mix = v(ParamId::chorus_mix);
    cp.noise = v(ParamId::chorus_noise);
    chorus_.setParams(cp);
    EchoParams ep;
    ep.type = idx(ParamId::echo_type);
    ep.timeMs = v(ParamId::echo_time);
    ep.sync = idx(ParamId::echo_sync);
    ep.heads = idx(ParamId::echo_heads);
    ep.feedback = v(ParamId::echo_feedback);
    ep.tone = v(ParamId::echo_tone);
    ep.spread = v(ParamId::echo_spread);
    ep.wow = v(ParamId::echo_wow);
    ep.mix = v(ParamId::echo_mix);
    echo_.setParams(ep);
    ReverbParams rp;
    rp.size = v(ParamId::reverb_size);
    rp.decay = v(ParamId::reverb_decay);
    rp.damping = v(ParamId::reverb_damping);
    rp.mod = v(ParamId::reverb_mod);
    rp.diffusion = v(ParamId::reverb_diffusion);
    rp.predelayMs = v(ParamId::reverb_predelay);
    rp.shimmer = v(ParamId::reverb_shimmer);
    rp.freeze = v(ParamId::reverb_freeze) >= 0.5f;
    rp.mix = v(ParamId::reverb_mix);
    reverb_.setParams(rp);
    TapeParams tp;
    tp.drive = v(ParamId::tape_drive);
    tp.bump = v(ParamId::tape_bump);
    tp.hfLoss = v(ParamId::tape_hf_loss);
    tp.wow = v(ParamId::tape_wow);
    tp.flutter = v(ParamId::tape_flutter);
    tp.drift = v(ParamId::tape_drift);
    tp.sag = v(ParamId::tape_sag);
    tp.dropouts = v(ParamId::tape_dropouts);
    tp.dropoutDepth = v(ParamId::tape_dropout_depth);
    tp.azimuth = v(ParamId::tape_azimuth);
    tp.print = v(ParamId::tape_print);
    tp.generations = v(ParamId::tape_generations);
    tp.extraWow = eff_.extraWow + modWow_;
    tape_.setParams(tp);
    tracking_.setParams(v(ParamId::tracking), v(ParamId::tracking_drift));
    tapeStop_.setHeld(v(ParamId::tape_stop) >= 0.5f);
    tapeStop_.setTimes(v(ParamId::tape_stop_time), v(ParamId::tape_start_time));
    tapeStop_.tick();
    tape_.setTransportSpeed(tapeStop_.speed());
    NoiseParams np;
    np.hiss = v(ParamId::hiss);
    np.hum = v(ParamId::hum);
    np.crackle = v(ParamId::crackle);
    np.rumble = v(ParamId::rumble);
    np.crackleSize = v(ParamId::crackle_size);
    np.hum60 = v(ParamId::hum_freq) >= 0.5f;
    np.gate = v(ParamId::noise_gate) >= 0.5f;
    noise_.setParams(np);
    cellSpeed_ = tape_.speedNow();
    cellNotes_ = voices_.activeVoices() > 0;
    cellGainDb_ = v(ParamId::master_gain);
    cellQuietThr_ = 3.1623e-6f + chorus_.hissFloor();   // -110 dBFS, and the deck's own BBD hiss is not residue
    cellWidth_ = v(ParamId::width);
}

void Engine::reseedRandom(std::uint32_t variation) {
    const std::uint64_t grid = counter_ / static_cast<std::uint64_t>(kGrid);
    tape_.reseed(variation, grid);
    tracking_.reseed(variation, grid);
    noise_.reseed(variation, grid);
    chorus_.reseed(variation, grid);
    echo_.reseed(variation, grid);
    lfoGlobal_[0].reseedLive(variation, grid);
    lfoGlobal_[1].reseedLive(variation, grid);
}

void Engine::alignToTransport(int numFrames) {
    const double pos = transport_.positionSamples;
    bool realign = false;
    if (transport_.playing) {
        if (!playingPrev_) realign = true;
        else if (pos != posPrev_) {
            const double d = pos - expectedPos_;
            realign = d > static_cast<double>(kGrid) || d < -static_cast<double>(kGrid);
        }
    }
    if (realign) {
        double r = std::floor(pos + 0.5);
        if (!(r > 0.0)) r = 0.0;
        std::uint64_t c = static_cast<std::uint64_t>(r);
        c -= c % static_cast<std::uint64_t>(kGrid);
        const bool freshDeck = !playingPrev_ && voices_.activeVoices() == 0 && tapeStop_.speed() == 1.0f && quietRun_ >= static_cast<long>(0.1 * sampleRate_);
        if (c != counter_) {
            counter_ = c;
            for (int k = 0; k < qCount_; ++k) queue_[(qHead_ + k) % kEventQueue].time = c;   // pending events apply at once, in order
        }
        if (freshDeck) {
            resetState(c, false);   // silent stop-to-play edge: a fresh deck at this position
        } else {
            reseedPending_ = true;
        }
    }
    playingPrev_ = transport_.playing;
    posPrev_ = pos;
    expectedPos_ = pos + static_cast<double>(numFrames);
}

void Engine::process(float* left, float* right, int numFrames, const Event* events, int numEvents) {
    if (numFrames <= 0 || !left || !right) return;
    if (ftz_) enableFlushToZero();
    alignToTransport(numFrames);

    for (int i = 0; i < numEvents; ++i) {
        int off = events[i].offset;
        if (off < 0) off = 0;
        if (off >= numFrames) off = numFrames - 1;
        pushPending(counter_ + static_cast<uint64_t>(off), events[i]);
    }

    for (int i = 0; i < numFrames; ++i) left[i] = right[i] = 0.0f;

    int pos = 0;
    while (pos < numFrames) {
        const int phase = static_cast<int>(counter_ % kGrid);
        if (phase == 0) { tick(); buildVoiceParams(pos); }
        const int rest = kGrid - phase;
        const int seg = (numFrames - pos) < rest ? (numFrames - pos) : rest;
        stepSmoothers(seg);
        voiceParams_.cellOffset = phase;
        voices_.render(left + pos, right + pos, seg, voiceParams_);
        pulse_.process(left + pos, right + pos, seg, cellBeat0_, phase, cellBpm_);
        chorus_.process(left + pos, right + pos, seg);
        echo_.process(left + pos, right + pos, seg, static_cast<float>(cellBpm_));
        reverb_.process(left + pos, right + pos, seg);
        tape_.process(left + pos, right + pos, seg);
        for (int k = 0; k < seg; ++k) {   // the music and its tails (after the tape; the tracking buzz, the noise floor and the chorus hiss are generated, not residue) below -110 dBFS plus the chorus hiss?
            const float a = left[pos + k], b = right[pos + k];
            if ((a < cellQuietThr_ && a > -cellQuietThr_) && (b < cellQuietThr_ && b > -cellQuietThr_)) { if (quietRun_ < (1L << 30)) ++quietRun_; }
            else quietRun_ = 0;
        }
        tracking_.process(left + pos, right + pos, seg);
        tapeStop_.process(left + pos, right + pos, seg);
        noise_.process(left + pos, right + pos, seg, cellSpeed_, cellNotes_);
        output_.process(left + pos, right + pos, seg, cellGainDb_, cellWidth_);
        pos += seg;
        counter_ += static_cast<uint64_t>(seg);
    }

    if (poisonNext_) {   // test only
        poisonNext_ = false;
        left[0] = std::numeric_limits<float>::quiet_NaN();
    }
    float pl = 0.0f, pr = 0.0f;
    bool bad = false;
    for (int i = 0; i < numFrames; ++i) {
        const float a = std::fabs(left[i]), b = std::fabs(right[i]);
        if (a > pl) pl = a;
        if (b > pr) pr = b;
        if (!(a <= std::numeric_limits<float>::max()) || !(b <= std::numeric_limits<float>::max())) bad = true;   // NaN or Inf
    }
    if (bad) {
        // Last line of defence: whatever blew up, never hand a non-finite sample to the host, and start the
        // processing state afresh (a NaN in a feedback loop would otherwise stay there for good).
        for (int i = 0; i < numFrames; ++i) left[i] = right[i] = 0.0f;
        resetState(counter_, false);
        pl = pr = 0.0f;
    }
    meters_.peakL = pl;
    meters_.peakR = pr;
    meters_.activeVoices = voices_.activeVoices();
    meters_.tapeSpeed = tape_.speedNow();
    meters_.wowNow = tape_.wowNow();
    meters_.dropoutNow = tape_.dropoutNow();
    meters_.trackingErrorNow = tracking_.errorNow();
}

}  // namespace td
