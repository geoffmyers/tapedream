// Standard MIDI File reader (type 0/1, running status, tempo map) producing engine-ready events.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "tapedream/engine.h"

namespace td {

struct TimedEvent {
    double seconds = 0.0;  // absolute time, tempo map applied
    EventType type = EventType::NoteOn;
    uint8_t channel = 0;
    uint8_t data1 = 0;
    uint8_t data2 = 0;
    float value = 0.0f;    // PitchBend -1..1 (8192 = 0), ChannelPressure 0..1
};

// Parses SMF bytes / a file. Throws std::runtime_error on malformed or SMPTE-timed files.
// Events are sorted by time (stable across tracks). Other events (meta, sysex, program change,
// poly pressure) are skipped; CC120/CC123 stay ControlChange events.
std::vector<TimedEvent> parseMidi(const std::vector<uint8_t>& bytes);
std::vector<TimedEvent> readMidiFile(const std::string& path);

}  // namespace td
