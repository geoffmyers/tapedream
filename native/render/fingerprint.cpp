#include "fingerprint.h"

#include <algorithm>
#include <cmath>
#include <complex>
#include <cstdio>
#include <stdexcept>

#include <nlohmann/json.hpp>

namespace td {

namespace {

constexpr double kPi = 3.14159265358979323846;

double clampDb(double db) { return db < kFpFloorDb ? kFpFloorDb : db; }
double round2(double x) { return std::round(x * 100.0) / 100.0; }

void fft(std::vector<std::complex<double>>& a, const std::vector<std::complex<double>>& tw) {
    const size_t n = a.size();
    for (size_t i = 1, j = 0; i < n; ++i) {  // bit reversal
        size_t bit = n >> 1;
        for (; j & bit; bit >>= 1) j ^= bit;
        j ^= bit;
        if (i < j) std::swap(a[i], a[j]);
    }
    for (size_t len = 2; len <= n; len <<= 1) {
        const size_t step = n / len;
        for (size_t i = 0; i < n; i += len)
            for (size_t k = 0; k < len / 2; ++k) {
                const std::complex<double> u = a[i + k], v = a[i + k + len / 2] * tw[k * step];
                a[i + k] = u + v;
                a[i + k + len / 2] = u - v;
            }
    }
}

}  // namespace

Fingerprint computeFingerprint(const WavData& wav) {
    Fingerprint fp;
    fp.sampleRate = wav.sampleRate;
    fp.channels = wav.channels;
    const size_t frames = wav.frames();
    const size_t win = static_cast<size_t>(std::llround(kFpWindowSeconds * wav.sampleRate));
    const size_t windows = (frames + win - 1) / win;
    size_t fftSize = 1;
    while (fftSize < win) fftSize <<= 1;

    std::vector<double> hann(win);
    double s1 = 0.0;
    for (size_t i = 0; i < win; ++i) {
        hann[i] = 0.5 - 0.5 * std::cos(2.0 * kPi * static_cast<double>(i) / static_cast<double>(win));
        s1 += hann[i];
    }
    std::vector<std::complex<double>> tw(fftSize / 2);
    for (size_t k = 0; k < tw.size(); ++k)
        tw[k] = std::polar(1.0, -2.0 * kPi * static_cast<double>(k) / static_cast<double>(fftSize));

    // Octave band k covers [c/sqrt2, c*sqrt2): bin ranges are fixed by the rate and FFT size.
    size_t lo[kFpBands], hi[kFpBands];
    const double binHz = static_cast<double>(wav.sampleRate) / static_cast<double>(fftSize);
    for (int b = 0; b < kFpBands; ++b) {
        lo[b] = static_cast<size_t>(std::ceil(kFpBandCentres[b] / std::sqrt(2.0) / binHz));
        hi[b] = static_cast<size_t>(std::ceil(kFpBandCentres[b] * std::sqrt(2.0) / binHz));
        hi[b] = std::min(hi[b], fftSize / 2);
    }

    fp.rmsDb.assign(static_cast<size_t>(wav.channels), {});
    fp.bandDb.assign(static_cast<size_t>(wav.channels), {});
    std::vector<std::complex<double>> buf(fftSize);
    for (int ch = 0; ch < wav.channels; ++ch) {
        for (size_t w = 0; w < windows; ++w) {
            std::fill(buf.begin(), buf.end(), std::complex<double>(0.0, 0.0));
            double sumSq = 0.0;
            for (size_t i = 0; i < win; ++i) {
                const size_t f = w * win + i;
                if (f >= frames) break;
                const double x = wav.samples[f * static_cast<size_t>(wav.channels) + static_cast<size_t>(ch)];
                sumSq += x * x;
                buf[i] = x * hann[i];
            }
            fp.rmsDb[static_cast<size_t>(ch)].push_back(
                clampDb(10.0 * std::log10(std::max(sumSq / static_cast<double>(win), 1e-30))));
            fft(buf, tw);
            std::array<double, kFpBands> bands{};
            for (int b = 0; b < kFpBands; ++b) {
                double p = 0.0;
                for (size_t k = std::max<size_t>(lo[b], 1); k < hi[b]; ++k) p += 2.0 * std::norm(buf[k]) / (s1 * s1);
                bands[static_cast<size_t>(b)] = clampDb(10.0 * std::log10(std::max(p, 1e-30)));
            }
            fp.bandDb[static_cast<size_t>(ch)].push_back(bands);
        }
    }
    return fp;
}

std::string fingerprintToJson(const Fingerprint& fp) {
    nlohmann::json j;
    j["format"] = "tapedream-fingerprint";
    j["version"] = 1;
    j["sample_rate"] = fp.sampleRate;
    j["window_ms"] = 100;
    j["bands_hz"] = std::vector<double>(kFpBandCentres, kFpBandCentres + kFpBands);
    nlohmann::json chans = nlohmann::json::array();
    for (size_t c = 0; c < fp.rmsDb.size(); ++c) {
        nlohmann::json rms = nlohmann::json::array(), bands = nlohmann::json::array();
        for (size_t w = 0; w < fp.rmsDb[c].size(); ++w) {
            rms.push_back(round2(fp.rmsDb[c][w]));
            nlohmann::json row = nlohmann::json::array();
            for (double v : fp.bandDb[c][w]) row.push_back(round2(v));
            bands.push_back(row);
        }
        chans.push_back({{"rms_db", rms}, {"bands_db", bands}});
    }
    j["channels"] = chans;
    return j.dump(1) + "\n";
}

Fingerprint fingerprintFromJson(const std::string& text) {
    try {
        const nlohmann::json j = nlohmann::json::parse(text);
        if (j.value("format", std::string()) != "tapedream-fingerprint") throw std::runtime_error("not a fingerprint");
        Fingerprint fp;
        fp.sampleRate = j.at("sample_rate").get<int>();
        for (const auto& c : j.at("channels")) {
            fp.rmsDb.push_back(c.at("rms_db").get<std::vector<double>>());
            std::vector<std::array<double, kFpBands>> rows;
            for (const auto& r : c.at("bands_db")) {
                if (r.size() != kFpBands) throw std::runtime_error("bad band row");
                std::array<double, kFpBands> a{};
                for (int b = 0; b < kFpBands; ++b) a[static_cast<size_t>(b)] = r[static_cast<size_t>(b)].get<double>();
                rows.push_back(a);
            }
            fp.bandDb.push_back(rows);
        }
        fp.channels = static_cast<int>(fp.rmsDb.size());
        return fp;
    } catch (const std::exception& e) {
        throw std::runtime_error(std::string("fingerprint: ") + e.what());
    }
}

FingerprintDiff compareFingerprints(const Fingerprint& a, const Fingerprint& b) {
    FingerprintDiff d;
    if (a.rmsDb.size() != b.rmsDb.size()) { d.shapeMismatch = true; return d; }
    auto cell = [&](double x, double y) {
        if (!std::isfinite(x) || !std::isfinite(y)) { d.nonFinite = true; return; }   // NaN compares false with everything
        if (x <= kFpFloorDb && y <= kFpFloorDb) return;  // both below the floor: ignored
        d.maxDiffDb = std::max(d.maxDiffDb, std::fabs(x - y));
    };
    for (size_t c = 0; c < a.rmsDb.size(); ++c) {
        if (a.rmsDb[c].size() != b.rmsDb[c].size()) { d.shapeMismatch = true; return d; }
        for (size_t w = 0; w < a.rmsDb[c].size(); ++w) {
            cell(a.rmsDb[c][w], b.rmsDb[c][w]);
            for (int k = 0; k < kFpBands; ++k) cell(a.bandDb[c][w][static_cast<size_t>(k)], b.bandDb[c][w][static_cast<size_t>(k)]);
        }
    }
    return d;
}

}  // namespace td
