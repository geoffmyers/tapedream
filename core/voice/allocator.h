// Voice allocation (poly, unison, mono) with sustain pedal and de-clicked stealing.
//
// Poly: steal order: oldest released voice (by note-on age), then oldest held voice. A stolen voice
// fades out over 2 ms and the new note starts on the sample the fade reaches silence.
// Unison: every voice plays the newest note, spread symmetrically in detune and pan.
// Mono: voice 0 only, last-note priority over an 8-deep note stack; a note pressed while another
// key is held changes pitch without retriggering (legato) and releasing the top key returns to
// the most recent key still held. Glide always applies in mono, and in poly/unison only when the
// glide time exceeds kPolyGlideMin.
#pragma once
#include <array>
#include <cstdint>

#include "voice/voice.h"

namespace td {

class VoiceAllocator {
public:
    static constexpr int kMaxVoices = 8;
    static constexpr float kStealFadeMs = 2.0f;
    static constexpr float kPolyGlideMin = 0.005f;
    static constexpr int kNoteStack = 8;
    static constexpr float kUnisonGain = 0.35355339f;   // 1 / sqrt(8)
    enum class Mode : uint8_t { Poly, Unison, Mono };

    void prepare(double sampleRate);
    void reset();

    // Switching mode releases every sounding voice (pedal state is kept), so nothing sticks.
    void setMode(Mode m);
    void setGlide(float seconds) { glide_ = seconds; }
    Mode mode() const { return mode_; }
    // Number of times a voice actually started a note (a diagnostic: a note never starts twice).
    int noteStartCount() const { return starts_; }

    // velocity is 0..127. Returns the index of the voice that will play the note.
    int noteOn(int note, float velocity);
    void noteOff(int note);
    void setSustain(bool down);
    void allNotesOff();   // releases everything (pedal is cleared too)
    void allSoundOff();   // 2 ms fade of everything

    void render(float* l, float* r, int n, const VoiceParams& p);

    int activeVoices() const;
    int voiceNote(int index) const { return slots_[index].note; }
    // Pitch (MIDI semitones, with glide, bend, detune) and pan (-1..1) of a voice at its last rendered sample.
    float voicePitchSemitones(int index) const { return slots_[index].voice.lastPitchSemitones(); }
    float voicePan(int index) const { return slots_[index].voice.pan(); }
    bool voiceIdle(int index) const { return isFree(slots_[index]); }

private:
    enum class State : uint8_t { Free, Held, Sustained, Released };
    struct Slot {
        Voice voice;
        State state = State::Free;
        int note = -1;
        uint64_t age = 0;
        bool pending = false;     // waiting for the steal fade to finish
        float pendingVelocity = 0.0f;
        bool pendingGlide = false;
        float unisonPos = 0.0f;   // -1..1, set while a unison note is (about to be) playing
    };
    struct StackEntry {
        int note = 0;
        float velocity = 0.0f;
        bool sustained = false;   // key released while the pedal is down
    };
    static bool isFree(const Slot& s) { return !s.pending && s.voice.isIdle(); }
    int findSlotFor() const;
    void startNote(int index, int note, float velocity, bool glide, float unisonPos);
    void launch(Slot& s);
    void startPending(Slot& s) { launch(s); }
    void releaseAll();
    void monoNoteOn(int note, float velocity);
    void monoNoteOff(int note);
    void monoPedalUp();
    void monoTopChanged();   // after the top of the stack changed: legato to the new top, or release
    void monoRemove(int note);

    std::array<Slot, kMaxVoices> slots_{};
    uint64_t ageCounter_ = 0;
    bool sustain_ = false;
    Mode mode_ = Mode::Poly;
    float glide_ = 0.001f;
    int starts_ = 0;
    std::array<StackEntry, kNoteStack> stack_{};
    int stackCount_ = 0;
};

}  // namespace td
