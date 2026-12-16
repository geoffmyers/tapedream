// Web MIDI input: device picker (all inputs by default), channel filter (omni by default) and
// hot-plug. Only whole messages are handled (Web MIDI never delivers running status).

/**
 * @param {ArrayLike<number>} bytes one complete MIDI message
 * @returns {{type:string, channel:number}|null} noteOn/noteOff {note,velocity}, pitchBend {value -1..1},
 *   cc {cc,value 0..127}, pressure {value 0..1}; anything else (clock, program change, sysex...) is null
 */
export function parseMidiMessage(bytes) {
  if (!bytes || bytes.length === 0) return null;
  const status = bytes[0];
  if (status < 0x80 || status >= 0xf0) return null;
  const channel = status & 0x0f;
  const d1 = bytes[1] & 0x7f;
  const d2 = (bytes[2] ?? 0) & 0x7f;
  switch (status & 0xf0) {
    case 0x80:
      return { type: 'noteOff', channel, note: d1, velocity: d2 };
    case 0x90:
      return d2 === 0 ? { type: 'noteOff', channel, note: d1, velocity: 0 } : { type: 'noteOn', channel, note: d1, velocity: d2 };
    case 0xb0:
      return { type: 'cc', channel, cc: d1, value: d2 };
    case 0xd0:
      return { type: 'pressure', channel, value: d1 / 127 };
    case 0xe0: {
      const raw = (d2 << 7) | d1; // 0..16383, centre 8192
      // (raw - 8192) / 8192 clamped to 1, exactly as the native renderer, the MIDI file reader and the plug-in scale it
      return { type: 'pitchBend', channel, value: Math.min(1, (raw - 8192) / 8192) };
    }
    default:
      return null;
  }
}

/**
 * @param {{onMessage:(m:object)=>void, onDevices:(list:{id:string,name:string}[])=>void,
 *          requestAccess?:()=>Promise<object>}} opts
 */
export function createMidiInput({ onMessage, onDevices, requestAccess }) {
  let access = null;
  let selected = 'all'; // 'all' or an input id
  let channel = 0; // 0 = omni, 1..16
  const request = requestAccess ?? (() => globalThis.navigator.requestMIDIAccess({ sysex: false }));

  const handler = (input) => (ev) => {
    if (selected !== 'all' && input.id !== selected) return;
    const m = parseMidiMessage(ev.data);
    if (!m) return;
    if (channel !== 0 && m.channel !== channel - 1) return;
    onMessage(m);
  };

  function refresh() {
    const list = [];
    for (const input of access.inputs.values()) {
      if (input.state && input.state !== 'connected') continue;
      input.onmidimessage = handler(input);
      list.push({ id: input.id, name: input.name || input.id });
    }
    onDevices(list);
  }

  return {
    async start() {
      try {
        access = await request();
      } catch (e) {
        return { ok: false, error: String(e?.message ?? e) };
      }
      access.addEventListener('statechange', refresh);
      refresh();
      return { ok: true };
    },
    selectDevice(id) {
      selected = id || 'all';
    },
    setChannel(ch) {
      channel = Math.max(0, Math.min(16, ch | 0));
    },
  };
}
