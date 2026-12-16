// Minimal WAV I/O for the offline tools: writes 32-bit float stereo; reads float32 and 16/24-bit PCM.
#pragma once
#include <string>
#include <vector>

namespace td {

struct WavData {
    int sampleRate = 48000;
    int channels = 2;
    std::vector<float> samples;  // interleaved
    size_t frames() const { return channels > 0 ? samples.size() / static_cast<size_t>(channels) : 0; }
};

// Throw std::runtime_error on I/O or format errors.
void writeWavFloat(const std::string& path, const WavData& wav);
WavData readWav(const std::string& path);

}  // namespace td
