/* Flat C interface to the Tapedream engine, used by the WASM build and any non-C++ host.
 * Not thread-safe: call from one thread (the audio thread). Events queued since the last
 * td_process apply at offset 0 of that block. */
#ifndef TAPEDREAM_C_API_H
#define TAPEDREAM_C_API_H

#ifdef __EMSCRIPTEN__
#include <emscripten.h>
#define TD_API EMSCRIPTEN_KEEPALIVE
#else
#define TD_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

typedef struct td_engine td_engine;

TD_API td_engine* td_create(double sample_rate, int max_block);
TD_API void td_destroy(td_engine* e);

TD_API void td_set_param(td_engine* e, int index, float plain);
TD_API float td_get_param(td_engine* e, int index);
TD_API int td_num_params(void);

TD_API void td_note_on(td_engine* e, int note, int velocity);   /* velocity 0 = note off */
TD_API void td_note_off(td_engine* e, int note);
TD_API void td_pitch_bend(td_engine* e, float bend);            /* -1..1 */
TD_API void td_cc(td_engine* e, int cc, int value);
TD_API void td_pressure(td_engine* e, float pressure);          /* 0..1 */
TD_API void td_set_transport(td_engine* e, int playing, double position_samples, double bpm);

/* Queues an event at an exact sample offset inside the next td_process block. `type` is the
 * numeric td::EventType (0 NoteOn, 1 NoteOff, 2 PitchBend, 3 ControlChange, 4 ChannelPressure,
 * 5 AllNotesOff); an unknown type is ignored. Offsets are clamped into the block by the engine;
 * a caller must queue events in non-decreasing offset order. `value` is the bend (-1..1) or
 * pressure (0..1). The td_note_on / td_cc / ... calls above are this with offset 0. */
TD_API void td_queue_event(td_engine* e, int offset, int type, int channel, int data1, int data2, float value);

/* Clears all signal state (voices, queued events, tape) and snaps parameter smoothers to their
 * targets: call once after loading a preset so the first block starts settled. */
TD_API void td_reset(td_engine* e);

/* Renders `frames` samples (clamped to the max_block given to td_create) into td_left/td_right. */
TD_API void td_process(td_engine* e, int frames);
TD_API float* td_left(td_engine* e);
TD_API float* td_right(td_engine* e);

/* 0 peakL, 1 peakR, 2 active voices, 3 tape speed, 4 wow, 5 dropout, 6 tracking error */
TD_API float td_meter(td_engine* e, int which);

#ifdef __cplusplus
}
#endif
#endif
