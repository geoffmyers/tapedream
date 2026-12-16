#include "voice/allocator.h"

#include <cstddef>

namespace td {

void VoiceAllocator::prepare(double sampleRate) {
    for (int i = 0; i < kMaxVoices; ++i) slots_[static_cast<std::size_t>(i)].voice.prepare(sampleRate, i);
    reset();
}

void VoiceAllocator::reset() {
    for (auto& s : slots_) {
        s.voice.reset();
        s.state = State::Free;
        s.note = -1;
        s.age = 0;
        s.pending = false;
    }
    ageCounter_ = 0;
    sustain_ = false;
    stackCount_ = 0;
    starts_ = 0;
}

int VoiceAllocator::findSlotFor() const {
    for (int i = 0; i < kMaxVoices; ++i)
        if (isFree(slots_[i])) return i;
    int best = -1;
    for (int i = 0; i < kMaxVoices; ++i)  // oldest released
        if (slots_[i].state == State::Released && (best < 0 || slots_[i].age < slots_[best].age)) best = i;
    if (best >= 0) return best;
    for (int i = 0; i < kMaxVoices; ++i)  // oldest held
        if (best < 0 || slots_[i].age < slots_[best].age) best = i;
    return best;
}

void VoiceAllocator::launch(Slot& s) {
    s.pending = false;
    const bool uni = mode_ == Mode::Unison;
    s.voice.setUnison(uni, s.unisonPos, uni ? kUnisonGain : 1.0f);
    s.voice.noteOn(s.note, s.pendingVelocity, s.pendingGlide);
    ++starts_;
}

void VoiceAllocator::startNote(int index, int note, float velocity, bool glide, float unisonPos) {
    Slot& s = slots_[static_cast<std::size_t>(index)];
    const bool steal = !isFree(s);
    s.note = note;
    s.age = ++ageCounter_;
    s.state = State::Held;
    s.pendingVelocity = velocity;
    s.pendingGlide = glide;
    s.unisonPos = unisonPos;
    if (steal) {
        s.pending = true;
        s.voice.startFadeOut(kStealFadeMs);   // shortens a release in progress to 2 ms; pending starts when it ends
    } else {
        launch(s);
    }
}

int VoiceAllocator::noteOn(int note, float velocity) {
    const bool glide = glide_ > kPolyGlideMin;
    switch (mode_) {
        case Mode::Poly: {
            const int idx = findSlotFor();
            startNote(idx, note, velocity, glide, 0.0f);
            return idx;
        }
        case Mode::Unison:
            for (int i = 0; i < kMaxVoices; ++i)
                startNote(i, note, velocity, glide, (2.0f * static_cast<float>(i) - 7.0f) / 7.0f);
            return 0;
        case Mode::Mono:
            monoNoteOn(note, velocity);
            return 0;
    }
    return 0;
}

void VoiceAllocator::monoRemove(int note) {
    for (int k = 0; k < stackCount_; ++k) {
        if (stack_[static_cast<std::size_t>(k)].note != note) continue;
        for (int j = k; j + 1 < stackCount_; ++j) stack_[static_cast<std::size_t>(j)] = stack_[static_cast<std::size_t>(j + 1)];
        --stackCount_;
        return;
    }
}

void VoiceAllocator::monoNoteOn(int note, float velocity) {
    monoRemove(note);
    const bool keyHeld = stackCount_ > 0;
    if (stackCount_ == kNoteStack) {   // drop the oldest
        for (int j = 0; j + 1 < stackCount_; ++j) stack_[static_cast<std::size_t>(j)] = stack_[static_cast<std::size_t>(j + 1)];
        --stackCount_;
    }
    stack_[static_cast<std::size_t>(stackCount_++)] = StackEntry{note, velocity, false};
    Slot& s = slots_[0];
    if (keyHeld && !isFree(s)) {   // legato: no envelope retrigger
        s.note = note;
        s.state = State::Held;
        s.age = ++ageCounter_;
        if (!s.pending) s.voice.legatoNote(note);
    } else {
        startNote(0, note, velocity, true, 0.0f);
    }
}

void VoiceAllocator::monoTopChanged() {
    Slot& s = slots_[0];
    if (stackCount_ > 0) {
        const int note = stack_[static_cast<std::size_t>(stackCount_ - 1)].note;
        s.note = note;
        s.state = State::Held;
        if (!s.pending) s.voice.legatoNote(note);
    } else {
        s.state = State::Released;
        if (s.pending) s.pending = false;   // the note ended before it started: it never sounds
        else s.voice.noteOff();
    }
}

void VoiceAllocator::monoNoteOff(int note) {
    int at = -1;
    for (int k = 0; k < stackCount_; ++k)
        if (stack_[static_cast<std::size_t>(k)].note == note) at = k;
    if (at < 0) return;
    if (sustain_) { stack_[static_cast<std::size_t>(at)].sustained = true; return; }
    const bool wasTop = at == stackCount_ - 1;
    monoRemove(note);
    if (wasTop) monoTopChanged();
}

void VoiceAllocator::monoPedalUp() {
    if (stackCount_ == 0) return;
    const bool topSustained = stack_[static_cast<std::size_t>(stackCount_ - 1)].sustained;
    int w = 0;
    for (int k = 0; k < stackCount_; ++k)
        if (!stack_[static_cast<std::size_t>(k)].sustained) stack_[static_cast<std::size_t>(w++)] = stack_[static_cast<std::size_t>(k)];
    stackCount_ = w;
    if (topSustained) monoTopChanged();
}

void VoiceAllocator::noteOff(int note) {
    if (mode_ == Mode::Mono) { monoNoteOff(note); return; }
    for (auto& s : slots_) {
        if (s.note != note || s.state != State::Held) continue;
        if (sustain_) { s.state = State::Sustained; continue; }
        s.state = State::Released;
        if (s.pending) s.pending = false;   // the note ended before it started: it never sounds
        else s.voice.noteOff();
    }
}

void VoiceAllocator::setSustain(bool down) {
    if (down == sustain_) return;
    sustain_ = down;
    if (down) return;
    if (mode_ == Mode::Mono) { monoPedalUp(); return; }
    for (auto& s : slots_) {
        if (s.state != State::Sustained) continue;
        s.state = State::Released;
        if (s.pending) s.pending = false;
        else s.voice.noteOff();
    }
}

void VoiceAllocator::releaseAll() {
    stackCount_ = 0;
    for (auto& s : slots_) {
        if (s.state == State::Free || s.state == State::Released) continue;
        s.state = State::Released;
        if (s.pending) s.pending = false;
        else s.voice.noteOff();
    }
}

void VoiceAllocator::allNotesOff() {
    sustain_ = false;
    releaseAll();
}

void VoiceAllocator::allSoundOff() {
    sustain_ = false;
    stackCount_ = 0;
    for (auto& s : slots_) {
        s.pending = false;
        s.voice.startFadeOut(kStealFadeMs);
        if (s.state != State::Free) s.state = State::Released;
    }
}

void VoiceAllocator::setMode(Mode m) {
    if (m == mode_) return;
    releaseAll();
    mode_ = m;
}

void VoiceAllocator::render(float* l, float* r, int n, const VoiceParams& p) {
    for (auto& s : slots_) {
        if (s.pending) {
            // The voice is fading out; start the new note on the sample the fade ends.
            int fade = s.voice.fadeSamplesLeft();
            if (fade <= 0) fade = 0;
            const int first = fade < n ? fade : n;
            s.voice.render(l, r, first, p);
            if (s.voice.isIdle()) {
                startPending(s);
                VoiceParams rest = p;   // the second part starts `first` samples further into the cell
                rest.cellOffset = p.cellOffset + first;
                s.voice.render(l + first, r + first, n - first, rest);
            }
        } else if (!s.voice.isIdle()) {
            s.voice.render(l, r, n, p);
        }
    }
}

int VoiceAllocator::activeVoices() const {
    int c = 0;
    for (const auto& s : slots_)
        if (!isFree(s)) ++c;
    return c;
}

}  // namespace td
