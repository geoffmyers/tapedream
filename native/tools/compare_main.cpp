// tapedream-compare A.wav B.wav [--exact | --fingerprint]
// WAV mode: prints peak_diff_dbfs and rms_diff_dbfs; exit 0 if peak < -80 and rms < -100 dBFS.
//   A sample that is NaN or infinite in either file is never a match (exit 1, "nonfinite_samples N").
// --exact: exit 0 only if every sample is bit-identical (the same build on the same machine twice).
// Fingerprint mode: A and B are fingerprint JSON files; exit 0 if every cell is within 0.5 dB (a non-finite cell fails).
// Exit 1 on a difference, 2 on usage or I/O errors.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>

#include "fingerprint.h"
#include "wav.h"

namespace {
std::string slurp(const std::string& path) {
    std::ifstream f(path);
    if (!f) throw std::runtime_error("cannot open " + path);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}
double toDb(double x) { return x > 1e-10 ? 20.0 * std::log10(x) : -200.0; }
}  // namespace

int main(int argc, char** argv) {
    bool fingerprint = false, exact = false;
    std::string files[2];
    int nfiles = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--fingerprint") == 0) fingerprint = true;
        else if (std::strcmp(argv[i], "--exact") == 0) exact = true;
        else if (nfiles < 2) files[nfiles++] = argv[i];
        else nfiles = 3;
    }
    if (nfiles != 2 || (fingerprint && exact)) {
        std::fprintf(stderr, "usage: tapedream-compare A B [--exact | --fingerprint]\n");
        return 2;
    }
    try {
        if (fingerprint) {
            const td::Fingerprint a = td::fingerprintFromJson(slurp(files[0]));
            const td::Fingerprint b = td::fingerprintFromJson(slurp(files[1]));
            const td::FingerprintDiff d = td::compareFingerprints(a, b);
            if (d.shapeMismatch) {
                std::printf("fingerprint shape mismatch (channels or length differ)\n");
                return 1;
            }
            if (d.nonFinite) {
                std::printf("fingerprint has a non-finite cell\n");
                return 1;
            }
            std::printf("max_cell_diff_db %.3f\n", d.maxDiffDb);
            return d.maxDiffDb <= 0.5 ? 0 : 1;
        }
        const td::WavData a = td::readWav(files[0]);
        const td::WavData b = td::readWav(files[1]);
        if (a.channels != b.channels || a.sampleRate != b.sampleRate || a.samples.size() != b.samples.size()) {
            std::printf("format mismatch: %d ch / %d Hz / %zu frames vs %d ch / %d Hz / %zu frames\n", a.channels, a.sampleRate,
                        a.frames(), b.channels, b.sampleRate, b.frames());
            return 1;
        }
        size_t nonFinite = 0, differing = 0;
        double peak = 0.0, sumSq = 0.0;
        for (size_t i = 0; i < a.samples.size(); ++i) {
            if (!std::isfinite(a.samples[i]) || !std::isfinite(b.samples[i])) { ++nonFinite; continue; }
            if (std::memcmp(&a.samples[i], &b.samples[i], sizeof(float)) != 0) ++differing;
            const double d = static_cast<double>(a.samples[i]) - static_cast<double>(b.samples[i]);
            peak = std::max(peak, std::fabs(d));
            sumSq += d * d;
        }
        if (nonFinite > 0) {   // std::max and the dB maths would quietly swallow a NaN: a build that produces one must fail
            std::printf("nonfinite_samples %zu\n", nonFinite);
            return 1;
        }
        if (exact) {
            std::printf("differing_samples %zu\n", differing);
            return differing == 0 ? 0 : 1;
        }
        const double rms = a.samples.empty() ? 0.0 : std::sqrt(sumSq / static_cast<double>(a.samples.size()));
        const double peakDb = toDb(peak), rmsDb = toDb(rms);
        std::printf("peak_diff_dbfs %.2f\nrms_diff_dbfs %.2f\n", peakDb, rmsDb);
        return (peakDb < -80.0 && rmsDb < -100.0) ? 0 : 1;
    } catch (const std::exception& e) {
        std::fprintf(stderr, "tapedream-compare: %s\n", e.what());
        return 2;
    }
}
