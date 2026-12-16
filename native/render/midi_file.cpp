#include "midi_file.h"

#include <algorithm>
#include <fstream>
#include <stdexcept>

namespace td {

namespace {

struct Cursor {
    const std::vector<uint8_t>& b;
    size_t pos;
    size_t end;
    uint8_t u8() {
        if (pos >= end) throw std::runtime_error("midi: unexpected end of data");
        return b[pos++];
    }
    uint32_t be32() { uint32_t v = 0; for (int i = 0; i < 4; ++i) v = (v << 8) | u8(); return v; }
    uint16_t be16() { uint16_t v = u8(); return static_cast<uint16_t>((v << 8) | u8()); }
    uint32_t vlq() {
        uint32_t v = 0;
        for (int i = 0; i < 4; ++i) {
            const uint8_t c = u8();
            v = (v << 7) | (c & 0x7F);
            if (!(c & 0x80)) return v;
        }
        throw std::runtime_error("midi: bad variable-length quantity");
    }
};

struct RawEvent {
    uint64_t tick;
    int track;
    TimedEvent ev;
};
struct Tempo { uint64_t tick; uint32_t usPerBeat; };

}  // namespace

std::vector<TimedEvent> parseMidi(const std::vector<uint8_t>& bytes) {
    Cursor h{bytes, 0, bytes.size()};
    if (bytes.size() < 14 || bytes[0] != 'M' || bytes[1] != 'T' || bytes[2] != 'h' || bytes[3] != 'd')
        throw std::runtime_error("midi: not a Standard MIDI File");
    h.pos = 4;
    const uint32_t hlen = h.be32();
    const uint16_t format = h.be16();
    const uint16_t ntracks = h.be16();
    const uint16_t division = h.be16();
    if (hlen < 6) throw std::runtime_error("midi: bad header length");
    if (format > 1) throw std::runtime_error("midi: only format 0 and 1 are supported");
    if (division & 0x8000) throw std::runtime_error("midi: SMPTE time division is not supported");
    if (division == 0) throw std::runtime_error("midi: zero ticks per beat");
    size_t pos = 8 + hlen;

    std::vector<RawEvent> raw;
    std::vector<Tempo> tempos;
    for (int t = 0; t < ntracks; ++t) {
        // A chunk that is not "MTrk" is skipped (the SMF spec says readers must), up to the end of the data.
        while (pos + 8 <= bytes.size() && !(bytes[pos] == 'M' && bytes[pos + 1] == 'T' && bytes[pos + 2] == 'r' && bytes[pos + 3] == 'k')) {
            const size_t skip = (static_cast<size_t>(bytes[pos + 4]) << 24) | (static_cast<size_t>(bytes[pos + 5]) << 16) |
                                (static_cast<size_t>(bytes[pos + 6]) << 8) | static_cast<size_t>(bytes[pos + 7]);
            pos += 8 + skip;
        }
        Cursor c{bytes, pos, bytes.size()};
        if (pos + 8 > bytes.size()) throw std::runtime_error("midi: missing track chunk");
        c.pos = pos + 4;
        const uint32_t len = c.be32();
        c.end = std::min<size_t>(c.pos + len, bytes.size());
        pos = c.pos + len;
        uint64_t tick = 0;
        int running = 0;
        while (c.pos < c.end) {
            tick += c.vlq();
            uint8_t status = c.u8();
            if (status == 0xFF) {  // meta
                const uint8_t type = c.u8();
                const uint32_t mlen = c.vlq();
                if (c.pos + mlen > c.end) throw std::runtime_error("midi: meta event overruns track");
                if (type == 0x51 && mlen == 3)
                    tempos.push_back({tick, (static_cast<uint32_t>(bytes[c.pos]) << 16) | (static_cast<uint32_t>(bytes[c.pos + 1]) << 8) | bytes[c.pos + 2]});
                c.pos += mlen;
                running = 0;
                if (type == 0x2F) break;
                continue;
            }
            if (status == 0xF0 || status == 0xF7) {  // sysex
                const uint32_t slen = c.vlq();
                if (c.pos + slen > c.end) throw std::runtime_error("midi: sysex overruns track");
                c.pos += slen;
                running = 0;
                continue;
            }
            uint8_t first;
            if (status & 0x80) {
                running = status;
                first = c.u8();
            } else {
                if (!running) throw std::runtime_error("midi: data byte without running status");
                first = status;  // the byte just read is the first data byte
                status = static_cast<uint8_t>(running);
            }
            const int kind = status & 0xF0;
            const uint8_t ch = status & 0x0F;
            TimedEvent e;
            e.channel = ch;
            bool keep = true;
            switch (kind) {
                case 0x80: { const uint8_t v = c.u8(); (void)v; e.type = EventType::NoteOff; e.data1 = first; break; }
                case 0x90: { e.type = EventType::NoteOn; e.data1 = first; e.data2 = c.u8(); break; }
                case 0xA0: c.u8(); keep = false; break;
                case 0xB0: e.type = EventType::ControlChange; e.data1 = first; e.data2 = c.u8(); break;
                case 0xC0: keep = false; break;
                case 0xD0: e.type = EventType::ChannelPressure; e.value = static_cast<float>(first) / 127.0f; break;
                case 0xE0: {
                    const int v = first | (c.u8() << 7);
                    e.type = EventType::PitchBend;
                    e.value = std::clamp(static_cast<float>(v - 8192) / 8192.0f, -1.0f, 1.0f);
                    break;
                }
                default: throw std::runtime_error("midi: unsupported status byte");
            }
            if (keep) raw.push_back({tick, t, e});
        }
    }

    std::stable_sort(tempos.begin(), tempos.end(), [](const Tempo& a, const Tempo& b) { return a.tick < b.tick; });
    std::stable_sort(raw.begin(), raw.end(), [](const RawEvent& a, const RawEvent& b) {
        return a.tick != b.tick ? a.tick < b.tick : a.track < b.track;
    });

    // Walk the tempo map once (events are tick-sorted): seconds = accumulated + (tick - base) * tempo / division.
    std::vector<TimedEvent> out;
    out.reserve(raw.size());
    size_t ti = 0;
    uint64_t baseTick = 0;
    double baseSeconds = 0.0;
    double usPerBeat = 500000.0;
    for (const RawEvent& r : raw) {
        while (ti < tempos.size() && tempos[ti].tick <= r.tick) {
            baseSeconds += static_cast<double>(tempos[ti].tick - baseTick) * usPerBeat / 1e6 / division;
            baseTick = tempos[ti].tick;
            usPerBeat = tempos[ti].usPerBeat;
            ++ti;
        }
        TimedEvent e = r.ev;
        e.seconds = baseSeconds + static_cast<double>(r.tick - baseTick) * usPerBeat / 1e6 / division;
        out.push_back(e);
    }
    return out;
}

std::vector<TimedEvent> readMidiFile(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("midi: cannot open: " + path);
    std::vector<uint8_t> b((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return parseMidi(b);
}

}  // namespace td
