// tapedream-compare A.wav B.wav [--fingerprint]
// WAV mode: prints peak_diff_dbfs and rms_diff_dbfs; exit 0 if peak < -80 and rms < -100 dBFS.
// Fingerprint mode: A and B are fingerprint JSON files; exit 0 if every cell is within 0.5 dB.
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
    bool fingerprint = false;
    std::string files[2];
    int nfiles = 0;
    for (int i = 1; i < argc; ++i) {
        if (std::strcmp(argv[i], "--fingerprint") == 0) fingerprint = true;
        else if (nfiles < 2) files[nfiles++] = argv[i];
        else nfiles = 3;
    }
    if (nfiles != 2) {
        std::fprintf(stderr, "usage: tapedream-compare A B [--fingerprint]\n");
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
        double peak = 0.0, sumSq = 0.0;
        for (size_t i = 0; i < a.samples.size(); ++i) {
            const double d = static_cast<double>(a.samples[i]) - static_cast<double>(b.samples[i]);
            peak = std::max(peak, std::fabs(d));
            sumSq += d * d;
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
