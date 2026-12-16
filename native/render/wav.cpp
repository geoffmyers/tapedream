#include "wav.h"

#include <cstdint>
#include <cstring>
#include <fstream>
#include <stdexcept>

namespace td {

namespace {

void le16(std::vector<uint8_t>& v, uint16_t x) { v.push_back(static_cast<uint8_t>(x)); v.push_back(static_cast<uint8_t>(x >> 8)); }
void le32(std::vector<uint8_t>& v, uint32_t x) { for (int s = 0; s < 32; s += 8) v.push_back(static_cast<uint8_t>(x >> s)); }
uint16_t rd16(const uint8_t* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const uint8_t* p) { return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24); }

}  // namespace

void writeWavFloat(const std::string& path, const WavData& wav) {
    if (wav.channels < 1 || wav.channels > 16) throw std::runtime_error("wav: bad channel count");
    const uint32_t dataBytes = static_cast<uint32_t>(wav.samples.size() * sizeof(float));
    std::vector<uint8_t> h;
    h.insert(h.end(), {'R', 'I', 'F', 'F'});
    le32(h, 4 + (8 + 16) + (8 + dataBytes));
    h.insert(h.end(), {'W', 'A', 'V', 'E', 'f', 'm', 't', ' '});
    le32(h, 16);
    le16(h, 3);  // IEEE float
    le16(h, static_cast<uint16_t>(wav.channels));
    le32(h, static_cast<uint32_t>(wav.sampleRate));
    le32(h, static_cast<uint32_t>(wav.sampleRate) * static_cast<uint32_t>(wav.channels) * 4u);
    le16(h, static_cast<uint16_t>(wav.channels * 4));
    le16(h, 32);
    h.insert(h.end(), {'d', 'a', 't', 'a'});
    le32(h, dataBytes);
    std::ofstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("wav: cannot open for writing: " + path);
    f.write(reinterpret_cast<const char*>(h.data()), static_cast<std::streamsize>(h.size()));
    f.write(reinterpret_cast<const char*>(wav.samples.data()), static_cast<std::streamsize>(dataBytes));
    if (!f) throw std::runtime_error("wav: write failed: " + path);
}

WavData readWav(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("wav: cannot open: " + path);
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (b.size() < 12 || std::memcmp(b.data(), "RIFF", 4) != 0 || std::memcmp(b.data() + 8, "WAVE", 4) != 0)
        throw std::runtime_error("wav: not a RIFF/WAVE file: " + path);
    int tag = 0, channels = 0, bits = 0, rate = 0;
    const uint8_t* data = nullptr;
    size_t dataLen = 0;
    size_t pos = 12;
    while (pos + 8 <= b.size()) {
        const uint8_t* c = b.data() + pos;
        size_t len = rd32(c + 4);
        const size_t body = pos + 8;
        if (body + len > b.size()) len = b.size() - body;  // tolerate a truncated final chunk
        if (std::memcmp(c, "fmt ", 4) == 0 && len >= 16) {
            tag = rd16(c + 8);
            channels = rd16(c + 10);
            rate = static_cast<int>(rd32(c + 12));
            bits = rd16(c + 22);
            if (tag == 0xFFFE && len >= 26) tag = rd16(c + 8 + 24);  // extensible: sub-format code
        } else if (std::memcmp(c, "data", 4) == 0) {
            data = b.data() + body;
            dataLen = len;
        }
        pos = body + len + (len & 1);
    }
    if (!data || channels < 1) throw std::runtime_error("wav: missing fmt or data chunk: " + path);
    WavData w;
    w.sampleRate = rate;
    w.channels = channels;
    const size_t bytes = static_cast<size_t>(bits / 8);
    if (bytes == 0) throw std::runtime_error("wav: bad bit depth");
    const size_t n = dataLen / bytes;
    w.samples.resize(n);
    if (tag == 3 && bits == 32) {
        std::memcpy(w.samples.data(), data, n * 4);
    } else if (tag == 1 && bits == 16) {
        for (size_t i = 0; i < n; ++i) w.samples[i] = static_cast<float>(static_cast<int16_t>(rd16(data + 2 * i))) / 32768.0f;
    } else if (tag == 1 && bits == 24) {
        for (size_t i = 0; i < n; ++i) {
            const uint8_t* p = data + 3 * i;
            int32_t v = static_cast<int32_t>(static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16));
            if (v & 0x800000) v -= 0x1000000;
            w.samples[i] = static_cast<float>(v) / 8388608.0f;
        }
    } else {
        throw std::runtime_error("wav: unsupported format (need float32 or 16/24-bit PCM): " + path);
    }
    w.samples.resize(n - n % static_cast<size_t>(channels));
    return w;
}

}  // namespace td
