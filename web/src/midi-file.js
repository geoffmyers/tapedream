// Minimal Standard MIDI File reader (type 0/1, running status, tempo map): a line-for-line port of
// native/render/midi_file.cpp so the browser, the Node parity renderer and the native renderer all
// turn a file into the same events. Throws Error on malformed or SMPTE-timed files.

// Numeric values of td::EventType (core/include/tapedream/engine.h) and of td_queue_event's `type`.
export const EventType = Object.freeze({
  NoteOn: 0,
  NoteOff: 1,
  PitchBend: 2,
  ControlChange: 3,
  ChannelPressure: 4,
  AllNotesOff: 5,
});

class Cursor {
  constructor(bytes, pos, end) {
    this.b = bytes;
    this.pos = pos;
    this.end = end;
  }
  u8() {
    if (this.pos >= this.end) throw new Error('midi: unexpected end of data');
    return this.b[this.pos++];
  }
  be32() {
    let v = 0;
    for (let i = 0; i < 4; i++) v = v * 256 + this.u8();
    return v;
  }
  be16() {
    const v = this.u8();
    return (v << 8) | this.u8();
  }
  vlq() {
    let v = 0;
    for (let i = 0; i < 4; i++) {
      const c = this.u8();
      v = v * 128 + (c & 0x7f);
      if (!(c & 0x80)) return v;
    }
    throw new Error('midi: bad variable-length quantity');
  }
}

/**
 * @param {Uint8Array} bytes
 * @returns {{seconds:number,type:number,channel:number,data1:number,data2:number,value:number}[]}
 *   absolute time in seconds (tempo map applied), sorted by time (stable across tracks).
 */
export function parseMidi(bytes) {
  return parseMidiFile(bytes).events;
}

/**
 * Like parseMidi, and also the file's own first tempo, so a phrase can be played at the speed it was written for
 * (its notes then land on the tempo-synced echo and Pulse grid).
 * @param {Uint8Array} bytes
 * @returns {{events: ReturnType<typeof parseMidi>, bpm: number}} `bpm` is 120 when the file has no tempo event.
 */
export function parseMidiFile(bytes) {
  const h = new Cursor(bytes, 0, bytes.length);
  if (bytes.length < 14 || bytes[0] !== 0x4d || bytes[1] !== 0x54 || bytes[2] !== 0x68 || bytes[3] !== 0x64)
    throw new Error('midi: not a Standard MIDI File');
  h.pos = 4;
  const hlen = h.be32();
  const format = h.be16();
  const ntracks = h.be16();
  const division = h.be16();
  if (hlen < 6) throw new Error('midi: bad header length');
  if (format > 1) throw new Error('midi: only format 0 and 1 are supported');
  if (division & 0x8000) throw new Error('midi: SMPTE time division is not supported');
  if (division === 0) throw new Error('midi: zero ticks per beat');
  let pos = 8 + hlen;

  const raw = [];
  const tempos = [];
  for (let t = 0; t < ntracks; t++) {
    // A chunk that is not "MTrk" is skipped (the SMF spec says readers must), up to the end of the data.
    while (pos + 8 <= bytes.length && !(bytes[pos] === 0x4d && bytes[pos + 1] === 0x54 && bytes[pos + 2] === 0x72 && bytes[pos + 3] === 0x6b)) {
      pos += 8 + (bytes[pos + 4] * 16777216 + (bytes[pos + 5] << 16) + (bytes[pos + 6] << 8) + bytes[pos + 7]);
    }
    const c = new Cursor(bytes, pos, bytes.length);
    if (pos + 8 > bytes.length) throw new Error('midi: missing track chunk');
    c.pos = pos + 4;
    const len = c.be32();
    c.end = Math.min(c.pos + len, bytes.length);
    pos = c.pos + len;
    let tick = 0;
    let running = 0;
    while (c.pos < c.end) {
      tick += c.vlq();
      let status = c.u8();
      if (status === 0xff) {
        const type = c.u8();
        const mlen = c.vlq();
        if (c.pos + mlen > c.end) throw new Error('midi: meta event overruns track');
        if (type === 0x51 && mlen === 3)
          tempos.push({ tick, usPerBeat: (bytes[c.pos] << 16) | (bytes[c.pos + 1] << 8) | bytes[c.pos + 2] });
        c.pos += mlen;
        running = 0;
        if (type === 0x2f) break;
        continue;
      }
      if (status === 0xf0 || status === 0xf7) {
        const slen = c.vlq();
        if (c.pos + slen > c.end) throw new Error('midi: sysex overruns track');
        c.pos += slen;
        running = 0;
        continue;
      }
      let first;
      if (status & 0x80) {
        running = status;
        first = c.u8();
      } else {
        if (!running) throw new Error('midi: data byte without running status');
        first = status; // the byte just read is the first data byte
        status = running;
      }
      const kind = status & 0xf0;
      const e = { seconds: 0, type: 0, channel: status & 0x0f, data1: 0, data2: 0, value: 0 };
      let keep = true;
      switch (kind) {
        case 0x80:
          c.u8();
          e.type = EventType.NoteOff;
          e.data1 = first;
          break;
        case 0x90:
          e.type = EventType.NoteOn;
          e.data1 = first;
          e.data2 = c.u8();
          break;
        case 0xa0:
          c.u8();
          keep = false;
          break;
        case 0xb0:
          e.type = EventType.ControlChange;
          e.data1 = first;
          e.data2 = c.u8();
          break;
        case 0xc0:
          keep = false;
          break;
        case 0xd0:
          e.type = EventType.ChannelPressure;
          e.value = Math.fround(first / 127); // float(first) / 127.0f: correctly rounded float division
          break;
        case 0xe0: {
          const v = first | (c.u8() << 7);
          e.type = EventType.PitchBend;
          const f = (v - 8192) / 8192; // exact: a power-of-two divisor
          e.value = Math.fround(f < -1 ? -1 : f > 1 ? 1 : f);
          break;
        }
        default:
          throw new Error('midi: unsupported status byte');
      }
      if (keep) raw.push({ tick, track: t, ev: e });
    }
  }

  tempos.sort((a, b) => a.tick - b.tick); // Array.prototype.sort is stable
  raw.sort((a, b) => (a.tick !== b.tick ? a.tick - b.tick : a.track - b.track));

  // Same arithmetic, in the same order, as the C++ (double precision both sides).
  const out = [];
  let ti = 0;
  let baseTick = 0;
  let baseSeconds = 0.0;
  let usPerBeat = 500000.0;
  for (const r of raw) {
    while (ti < tempos.length && tempos[ti].tick <= r.tick) {
      baseSeconds += (((tempos[ti].tick - baseTick) * usPerBeat) / 1e6) / division;
      baseTick = tempos[ti].tick;
      usPerBeat = tempos[ti].usPerBeat;
      ++ti;
    }
    const e = r.ev;
    e.seconds = baseSeconds + (((r.tick - baseTick) * usPerBeat) / 1e6) / division;
    out.push(e);
  }
  const bpm = tempos.length && tempos[0].tick === 0 ? 60e6 / tempos[0].usPerBeat : 120; // a first tempo later than tick 0 leaves the opening at the default 120
  return { events: out, bpm: Number.isFinite(bpm) && bpm > 0 ? bpm : 120 };
}
