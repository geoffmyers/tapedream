// Modulation matrix: six slots, each routing one source to one destination with a bipolar amount.
// Pure and stateless. A voice evaluates it per sample with its own sources (envelopes, velocity,
// key tracking, note-random, a per-voice LFO) and the interpolated global ones (global LFOs, mod
// wheel, aftertouch); the engine evaluates it once per control tick with only the global sources
// for the global `wow` destination. Enum order matches mod*_src / mod*_dst in params.yaml.
#pragma once
#include <cstdint>

namespace td {

inline constexpr int kModSlots = 6;

enum class ModSrc : uint8_t { None, Lfo1, Lfo2, FilterEnv, AmpEnv, Velocity, ModWheel, Aftertouch, KeyTrack, NoteRandom };
enum class ModDst : uint8_t { None, Pitch, Osc2Pitch, PulseWidth, Cutoff, Resonance, Amp, Pan, Fm, Ring, Noise, Wow };

struct ModSlot {
    ModSrc src = ModSrc::None;
    ModDst dst = ModDst::None;
    float amount = 0.0f;   // -1..1
    bool active() const { return src != ModSrc::None && dst != ModDst::None && amount != 0.0f; }
};

// One LFO's value: centre, and the left / right values (the stereo phase offset; equal to the
// centre when the offset is 0). `global` is false while the LFO runs per voice.
struct ModLfoValue {
    float c = 0.0f, l = 0.0f, r = 0.0f;
    bool global = true;
};

struct ModInputs {
    ModLfoValue lfo[2];
    float filterEnv = 0.0f, ampEnv = 0.0f;   // 0..1
    float velocity = 0.0f;                   // 0..1
    float modWheel = 0.0f, aftertouch = 0.0f;   // 0..1
    float keyTrack = 0.0f;                   // -1..1: (note - 60) / 60
    float noteRandom = 0.0f;                 // -1..1, one draw per note
};

// Destination sums. Additive destinations are in the destination's own unit (semitones, octaves,
// 0..1 amounts); amp is a gain multiplier per channel; pan is split per channel for the stereo
// LFO offset (both equal when the offset is 0).
struct ModOutputs {
    float pitch = 0.0f, osc2Pitch = 0.0f;   // semitones
    float pulseWidth = 0.0f;
    float cutoff = 0.0f;                    // octaves
    float resonance = 0.0f;
    float panL = 0.0f, panR = 0.0f;
    float ampL = 1.0f, ampR = 1.0f;
    float fm = 0.0f, ring = 0.0f, noise = 0.0f;
    float wow = 0.0f;
};

struct ModMatrix {
    static constexpr float kPitchSemitones = 12.0f;
    static constexpr float kPulseWidth = 0.45f;
    static constexpr float kCutoffOctaves = 5.0f;

    // Wow is global: only sources that do not depend on a voice may drive it.
    static bool isGlobalSource(ModSrc s, const ModInputs& in) {
        switch (s) {
            case ModSrc::Lfo1: return in.lfo[0].global;
            case ModSrc::Lfo2: return in.lfo[1].global;
            case ModSrc::ModWheel:
            case ModSrc::Aftertouch: return true;
            default: return false;
        }
    }

    // Source value for channel 0 = centre, 1 = left, 2 = right (only LFOs differ per channel).
    static float source(ModSrc s, const ModInputs& in, int channel) {
        switch (s) {
            case ModSrc::Lfo1:
            case ModSrc::Lfo2: {
                const ModLfoValue& v = in.lfo[s == ModSrc::Lfo1 ? 0 : 1];
                return channel == 1 ? v.l : (channel == 2 ? v.r : v.c);
            }
            case ModSrc::FilterEnv: return in.filterEnv;
            case ModSrc::AmpEnv: return in.ampEnv;
            case ModSrc::Velocity: return in.velocity;
            case ModSrc::ModWheel: return in.modWheel;
            case ModSrc::Aftertouch: return in.aftertouch;
            case ModSrc::KeyTrack: return in.keyTrack;
            case ModSrc::NoteRandom: return in.noteRandom;
            default: return 0.0f;
        }
    }

    static void evaluate(const ModSlot* slots, const ModInputs& in, ModOutputs& out) {
        out = ModOutputs{};
        for (int i = 0; i < kModSlots; ++i) {
            const ModSlot& m = slots[i];
            if (!m.active()) continue;
            const float a = m.amount;
            const float v = source(m.src, in, 0);
            switch (m.dst) {
                case ModDst::Pitch: out.pitch += a * v * kPitchSemitones; break;
                case ModDst::Osc2Pitch: out.osc2Pitch += a * v * kPitchSemitones; break;
                case ModDst::PulseWidth: out.pulseWidth += a * v * kPulseWidth; break;
                case ModDst::Cutoff: out.cutoff += a * v * kCutoffOctaves; break;
                case ModDst::Resonance: out.resonance += a * v; break;
                case ModDst::Amp: {
                    const float gl = 1.0f + a * source(m.src, in, 1);
                    const float gr = 1.0f + a * source(m.src, in, 2);
                    out.ampL *= gl > 0.0f ? gl : 0.0f;
                    out.ampR *= gr > 0.0f ? gr : 0.0f;
                    break;
                }
                case ModDst::Pan:
                    out.panL += a * source(m.src, in, 1);
                    out.panR += a * source(m.src, in, 2);
                    break;
                case ModDst::Fm: out.fm += a * v; break;
                case ModDst::Ring: out.ring += a * v; break;
                case ModDst::Noise: out.noise += a * v; break;
                case ModDst::Wow:
                    if (isGlobalSource(m.src, in)) out.wow += a * v;
                    break;
                default: break;
            }
        }
    }
};

}  // namespace td
