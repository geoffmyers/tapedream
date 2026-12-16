// Spectral fingerprint of a render: per 100 ms window and channel, RMS dB and octave-band energy dB.
#pragma once
#include <array>
#include <string>
#include <vector>

#include "wav.h"

namespace td {

inline constexpr int kFpBands = 8;
inline constexpr double kFpBandCentres[kFpBands] = {62.5, 125.0, 250.0, 500.0, 1000.0, 2000.0, 4000.0, 8000.0};
inline constexpr double kFpFloorDb = -90.0;
inline constexpr double kFpWindowSeconds = 0.1;

struct Fingerprint {
    int sampleRate = 48000;
    int channels = 2;
    // [channel][window] -> rms dB; [channel][window][band] -> band dB. All clamped to >= kFpFloorDb.
    std::vector<std::vector<double>> rmsDb;
    std::vector<std::vector<std::array<double, kFpBands>>> bandDb;
};

Fingerprint computeFingerprint(const WavData& wav);
std::string fingerprintToJson(const Fingerprint& fp);
Fingerprint fingerprintFromJson(const std::string& text);  // throws std::runtime_error

struct FingerprintDiff {
    double maxDiffDb = 0.0;
    bool shapeMismatch = false;
    bool nonFinite = false;   // a cell was NaN or infinite: never a match
};
FingerprintDiff compareFingerprints(const Fingerprint& a, const Fingerprint& b);

}  // namespace td
