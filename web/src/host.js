// The UI's only dependency on the audio side. browser-host.js implements it over an AudioWorklet;
// juce-host.js implements it over the JUCE WebView parameter relays (the Audio Unit). The UI imports
// nothing else from the audio code.
//
//   interface Host {
//     setParam(index, plain)        set a parameter (plain value; the engine clamps)
//     getParam(index)               the last value set or received
//     onParamChange(cb)             cb(index, plain), also for changes that arrive from outside (MIDI CC, preset load)
//     beginGesture(index)           a drag starts (a plugin host records automation touch)
//     endGesture(index)
//     noteOn(note, vel)             vel 1..127
//     noteOff(note)
//     cc(cc, value)                 value 0..127
//     bend(v)                       -1..1
//     pressure(v)                   channel pressure 0..1
//     meters(): Meters              latest meters, never blocks
//     loadPreset(obj)               obj = { values: number[] } indexed by parameter index (parsePreset's result)
//     savePreset(name): object      the preset JSON object (format "tapedream-preset"), ready to stringify
//     onError(cb)                   cb(message) when the audio engine fails after start (the plugin never does)
//   }
//   Meters = { peakL, peakR, voices, tapeSpeed, wowNow, dropoutNow, trackingErrorNow, cpu, loops }

export const HOST_METHODS = Object.freeze([
  'setParam', 'getParam', 'onParamChange', 'beginGesture', 'endGesture',
  'noteOn', 'noteOff', 'cc', 'bend', 'pressure', 'meters', 'loadPreset', 'savePreset', 'onError',
]);

export const EMPTY_METERS = Object.freeze({
  peakL: 0, peakR: 0, voices: 0, tapeSpeed: 1, wowNow: 0, dropoutNow: 0, trackingErrorNow: 0, cpu: 0, loops: 0,
});

/** Throws if `host` lacks a method of the Host interface. */
export function assertHost(host) {
  for (const m of HOST_METHODS) {
    if (typeof host?.[m] !== 'function') throw new Error(`host is missing ${m}()`);
  }
  return host;
}
