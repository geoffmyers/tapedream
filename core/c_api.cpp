#include "tapedream/c_api.h"

#include <memory>
#include <vector>

#include "tapedream/engine.h"

namespace {

constexpr int kQueueCapacity = 1024;

}  // namespace

struct td_engine {
    td::Engine engine;
    std::vector<float> left, right;
    std::vector<td::Event> queue;   // reserved to kQueueCapacity: never reallocates
    int maxBlock = 0;

    void push(const td::Event& e) {
        if (static_cast<int>(queue.size()) >= kQueueCapacity) {
            // Overflow: drop the oldest event of the lowest drop class (see overflowDropClass);
            // never a note-off, CC64, CC120 or CC123.
            int victim = -1, victimClass = 3;
            for (int i = 0; i < static_cast<int>(queue.size()); ++i) {
                const int c = td::overflowDropClass(queue[i]);
                if (c < victimClass) { victim = i; victimClass = c; }
            }
            if (victim < 0) {
                if (td::overflowDropClass(e) < 3) return;   // drop the newcomer
                victim = 0;                                  // 1024 critical events in a row: unreachable in practice
            }
            queue.erase(queue.begin() + victim);
        }
        queue.push_back(e);
    }
};

namespace {
int clampInt(int v, int lo, int hi) { return v < lo ? lo : (v > hi ? hi : v); }
}

extern "C" {

td_engine* td_create(double sample_rate, int max_block) {
    if (max_block < 1) max_block = 1;
    auto e = std::make_unique<td_engine>();
    e->engine.prepare(sample_rate, max_block);
    e->maxBlock = max_block;
    e->left.assign(static_cast<size_t>(max_block), 0.0f);
    e->right.assign(static_cast<size_t>(max_block), 0.0f);
    e->queue.reserve(kQueueCapacity);
    return e.release();
}

void td_destroy(td_engine* e) { delete e; }

void td_set_param(td_engine* e, int index, float plain) {
    if (index < 0 || index >= td::kNumParams) return;
    e->engine.setParam(static_cast<td::ParamId>(index), plain);
}

float td_get_param(td_engine* e, int index) {
    if (index < 0 || index >= td::kNumParams) return 0.0f;
    return e->engine.getParam(static_cast<td::ParamId>(index));
}

int td_num_params(void) { return td::kNumParams; }

void td_note_on(td_engine* e, int note, int velocity) {
    const int v = clampInt(velocity, 0, 127);
    e->push(td::Event{0, v == 0 ? td::EventType::NoteOff : td::EventType::NoteOn, 0,
                      static_cast<uint8_t>(clampInt(note, 0, 127)), static_cast<uint8_t>(v), 0.0f});
}

void td_note_off(td_engine* e, int note) {
    e->push(td::Event{0, td::EventType::NoteOff, 0, static_cast<uint8_t>(clampInt(note, 0, 127)), 0, 0.0f});
}

void td_pitch_bend(td_engine* e, float bend) {
    e->push(td::Event{0, td::EventType::PitchBend, 0, 0, 0, bend});
}

void td_cc(td_engine* e, int cc, int value) {
    e->push(td::Event{0, td::EventType::ControlChange, 0, static_cast<uint8_t>(clampInt(cc, 0, 127)),
                      static_cast<uint8_t>(clampInt(value, 0, 127)), 0.0f});
}

void td_pressure(td_engine* e, float pressure) {
    e->push(td::Event{0, td::EventType::ChannelPressure, 0, 0, 0, pressure});
}

void td_queue_event(td_engine* e, int offset, int type, int channel, int data1, int data2, float value) {
    if (type < 0 || type > static_cast<int>(td::EventType::AllNotesOff)) return;
    e->push(td::Event{offset < 0 ? 0 : offset, static_cast<td::EventType>(type),
                      static_cast<uint8_t>(clampInt(channel, 0, 15)), static_cast<uint8_t>(clampInt(data1, 0, 127)),
                      static_cast<uint8_t>(clampInt(data2, 0, 127)), value});
}

void td_reset(td_engine* e) {
    e->queue.clear();
    e->engine.reset();
}

void td_set_transport(td_engine* e, int playing, double position_samples, double bpm) {
    e->engine.setTransport(td::Transport{playing != 0, position_samples, bpm});
}

void td_process(td_engine* e, int frames) {
    frames = clampInt(frames, 0, e->maxBlock);
    if (frames == 0) return;   // nothing to render: the queued events wait for the next call
    e->engine.process(e->left.data(), e->right.data(), frames, e->queue.data(),
                      static_cast<int>(e->queue.size()));
    e->queue.clear();
}

float* td_left(td_engine* e) { return e->left.data(); }
float* td_right(td_engine* e) { return e->right.data(); }

float td_meter(td_engine* e, int which) {
    const td::Meters& m = e->engine.meters();
    switch (which) {
        case 0: return m.peakL;
        case 1: return m.peakR;
        case 2: return static_cast<float>(m.activeVoices);
        case 3: return m.tapeSpeed;
        case 4: return m.wowNow;
        case 5: return m.dropoutNow;
        case 6: return m.trackingErrorNow;
        default: return 0.0f;
    }
}

}  // extern "C"
