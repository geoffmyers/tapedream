// Counter-based deterministic randomness. The only RNG the engine may use.
// A draw is a pure function of (seed, stream id, counter): no hidden state, no libm.
#pragma once
#include <cstdint>

namespace td {

// Fixed random-stream ids. Each purpose owns a block; the voice index is added to the base.
// Never reuse an id for two purposes (blocks are 20 wide, the engine has at most 8 voices).
namespace streams {
inline constexpr std::uint32_t kVoiceVariance = 100;   // + voice index
inline constexpr std::uint32_t kVoiceDrift = 120;      // + voice index
inline constexpr std::uint32_t kVoiceNoise = 140;      // + voice index
inline constexpr std::uint32_t kVoiceLfoPhase = 200;   // + voice index: start phase of the per-voice LFOs at note-on
inline constexpr std::uint32_t kGlobalLfo1 = 210;      // global LFO 1 sample-and-hold / smooth-random draws
inline constexpr std::uint32_t kGlobalLfo2 = 211;      // global LFO 2 sample-and-hold / smooth-random draws
inline constexpr std::uint32_t kVoiceLfo1Random = 220; // + voice index: per-voice LFO 1 random draws
inline constexpr std::uint32_t kVoiceLfo2Random = 230; // + voice index: per-voice LFO 2 random draws
inline constexpr std::uint32_t kVoiceNoteRandom = 240; // + voice index: the note_random mod source, one draw per note

// Tape machine, one stream per random process (300..319). Never reuse an id.
inline constexpr std::uint32_t kTapeWowRate = 300;       // wow rate wander
inline constexpr std::uint32_t kTapeWowAmp = 301;        // wow amplitude wander
inline constexpr std::uint32_t kTapeFlutterAmp1 = 302;   // 8 Hz flutter component amplitude and rate
inline constexpr std::uint32_t kTapeFlutterAmp2 = 303;   // 13 Hz flutter component amplitude and rate
inline constexpr std::uint32_t kTapeDrift = 304;         // slow speed drift
inline constexpr std::uint32_t kTapeSagTimer = 305;      // sag event arrivals
inline constexpr std::uint32_t kTapeSagDepth = 306;      // sag event depth
inline constexpr std::uint32_t kTapeDropoutTimer = 307;  // dropout arrivals
inline constexpr std::uint32_t kTapeDropoutLength = 308; // dropout durations
inline constexpr std::uint32_t kTapeAzimuthDelay = 309;  // azimuth inter-channel delay wander
inline constexpr std::uint32_t kTapeAzimuthTilt = 310;   // azimuth HF tilt wander
inline constexpr std::uint32_t kTapePrintLevel = 311;    // print-through level wander
inline constexpr std::uint32_t kTapePhases = 312;        // initial oscillator phases

// Playback noise floor (320..339).
inline constexpr std::uint32_t kNoiseHissL = 320;
inline constexpr std::uint32_t kNoiseHissR = 321;
inline constexpr std::uint32_t kNoiseCrackleTimer = 322;
inline constexpr std::uint32_t kNoiseCrackleAmp = 323;
inline constexpr std::uint32_t kNoiseRumbleL = 324;
inline constexpr std::uint32_t kNoiseRumbleR = 325;

// Effects (400..409). The reverb has no random streams: its line modulation is deterministic phase-offset LFOs.
inline constexpr std::uint32_t kChorusHissL = 400;     // BBD hiss, left
inline constexpr std::uint32_t kChorusHissR = 401;     // BBD hiss, right
inline constexpr std::uint32_t kEchoWow = 402;         // echo tape wow wander
inline constexpr std::uint32_t kEchoFlutter = 403;     // echo tape flutter wander
inline constexpr std::uint32_t kEchoGrainL = 404;      // analog echo grain noise, left
inline constexpr std::uint32_t kEchoGrainR = 405;      // analog echo grain noise, right

// Tracking errors (500..509).
inline constexpr std::uint32_t kTrackingDrift = 500;       // tracking drift wander
inline constexpr std::uint32_t kTrackingEvent = 501;       // head-switch event draws (fire, duration, offset)
inline constexpr std::uint32_t kTrackingBuzz = 502;        // buzz noise
inline constexpr std::uint32_t kTrackingLockTimer = 503;   // lock-loss arrivals
inline constexpr std::uint32_t kTrackingLockDraw = 504;    // lock-loss length, depth and kind
inline constexpr std::uint32_t kTrackingFlutterRate = 505; // level flutter rate wander
}  // namespace streams

inline std::uint64_t splitmix64(std::uint64_t z) {
    z += 0x9E3779B97F4A7C15ull;
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
}

inline std::uint64_t hash64(std::uint64_t seed, std::uint32_t stream, std::uint64_t counter) {
    const std::uint64_t k = splitmix64(seed ^ (static_cast<std::uint64_t>(stream) * 0xD1B54A32D192ED03ull));
    return splitmix64(k + counter * 0xA0761D6478BD642Full);
}

// [0, 1): top 24 bits, exactly representable in float.
inline float uniform01(std::uint64_t h) { return static_cast<float>(h >> 40) * (1.0f / 16777216.0f); }
// [-1, 1)
inline float bipolar(std::uint64_t h) { return uniform01(h) * 2.0f - 1.0f; }

class RandomStream {
public:
    explicit RandomStream(std::uint32_t streamId = 0) : stream_(streamId) {}
    void reseed(std::uint64_t seed, std::uint64_t counter) { seed_ = seed; counter_ = counter; }
    float nextUniform() { return uniform01(hash64(seed_, stream_, counter_++)); }
    float nextBipolar() { return bipolar(hash64(seed_, stream_, counter_++)); }
    // Sum of four uniforms, centred and scaled to unit variance (4 draws; sqrt(3) = 1/sd of the sum).
    float nextGaussianApprox() {
        // Separate statements: operand evaluation order is unspecified, and each draw advances the counter.
        const float u0 = nextUniform();
        const float u1 = nextUniform();
        const float u2 = nextUniform();
        const float u3 = nextUniform();
        const float s = ((u0 + u1) + u2) + u3;
        return (s - 2.0f) * 1.73205081f;
    }
    std::uint64_t counter() const { return counter_; }

private:
    std::uint32_t stream_;
    std::uint64_t seed_ = 0;
    std::uint64_t counter_ = 0;
};

// Smooth random walk in [-1, 1]: Catmull-Rom interpolation between random points drawn at
// `rate` Hz. Call tick() once per sample; a draw happens only when a segment ends, so the
// caller controls draw timing by controlling when tick() runs (the engine ticks on its grid).
class SmoothRandom {
public:
    void setRate(float hz, float sampleRate) { inc_ = hz / sampleRate; }
    float tick(RandomStream& rs) {
        if (!primed_) {
            for (float& p : pts_) p = rs.nextBipolar();
            primed_ = true;
        }
        // Catmull-Rom through pts_[1] -> pts_[2].
        const float a = pts_[0], b = pts_[1], c = pts_[2], d = pts_[3];
        const float t = phase_;
        const float t2 = t * t, t3 = t2 * t;
        float y = 0.5f * ((2.0f * b) + (-a + c) * t + (2.0f * a - 5.0f * b + 4.0f * c - d) * t2 +
                          (-a + 3.0f * b - 3.0f * c + d) * t3);
        if (y > 1.0f) y = 1.0f;                              // cubic can overshoot the points
        if (y < -1.0f) y = -1.0f;
        phase_ += inc_;                                      // advance after evaluating
        while (phase_ >= 1.0f) {
            phase_ -= 1.0f;
            pts_[0] = pts_[1]; pts_[1] = pts_[2]; pts_[2] = pts_[3];
            pts_[3] = rs.nextBipolar();
        }
        return y;
    }

private:
    float pts_[4] = {0, 0, 0, 0};
    float phase_ = 0.0f;
    float inc_ = 0.0f;
    bool primed_ = false;
};

}  // namespace td
