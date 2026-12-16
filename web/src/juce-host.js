// Host over the JUCE WebView (the Audio Unit's editor). Every engine parameter is a host parameter
// (plugin/Source/ParamLayout.cpp) with a WebSliderRelay named by the parameter id, so the DAW's automation lanes and
// this UI speak the same values. The relays carry the parameter's PLAIN value (the "scaled" value of JUCE's
// SliderState), so the UI's plain-value Host interface maps onto them directly.
//
// The JUCE frontend library is injected (main.js imports ./vendored/juce/index.js only inside the plugin, because that
// module defines window.__JUCE__ as a side effect), which also keeps this file testable in Node.
//
// Native functions (plugin/Source/Editor.cpp): loadPresetJson(text), savePresetJson(), listFactoryPresets() ->
// {presets, current}, getMeters() (polled here at 15 Hz) and noteFromUi(note, vel) (vel 0 = note off).
// Backend event: "presetChanged" {name, file} when the DAW selects a program.
import { PARAMS, PARAM_INDEX, clampPlain } from './generated/params.js';
import { EMPTY_METERS } from './host.js';
import { serializePreset } from './presets.js';

const CC_PARAMS = [PARAM_INDEX.age, PARAM_INDEX.dream, PARAM_INDEX.tracking]; // moved by MIDI CC83/84/82 inside the engine

/**
 * @param {{getSliderState:Function, getNativeFunction:Function, backend?:{addEventListener:Function}}} juce
 * @param {{pollMs?:number, timers?:{setInterval:Function, clearInterval:Function}}} [options]
 */
const GESTURE_TIMEOUT_MS = 30000; // a drag that never reports its end is ended after this long without movement

export function createJuceHost(juce, { pollMs = 1000 / 15, timers = globalThis, eventTarget = globalThis } = {}) {
  const values = PARAMS.map((p) => p.def);
  const listeners = new Set();
  const states = PARAMS.map((p) => juce.getSliderState(p.id));
  const ready = PARAMS.map(() => false); // the relay's range (start, end) has arrived
  const pending = PARAMS.map(() => undefined); // a value set before that
  const dragging = PARAMS.map(() => false);
  const gestureTimers = PARAMS.map(() => null); // watchdog per open gesture
  let meters = { ...EMPTY_METERS };
  let errorCb = null; // preset-load failures (the plugin's engine cannot stop under the UI)
  let presetCb = null;
  const lastCc = new Map(); // what the engine last reported for the CC-driven parameters

  const call = (name) => juce.getNativeFunction(name);
  const loadPresetJson = call('loadPresetJson');
  const noteFromUi = call('noteFromUi');
  const getMeters = call('getMeters');
  const listFactoryPresets = call('listFactoryPresets');
  const quiet = (promise) => Promise.resolve(promise).catch(() => {});
  const notify = (i) => listeners.forEach((cb) => cb(i, values[i]));

  // JUCE's SliderState maps a normalised value through its own start/end/skew (the range the relay announces). The
  // parameter's range is linear in plain space with skew 1 (the curve lives in the parameter's own conversion), so
  // plain -> normalised is (plain - start) / (end - start) with the range the relay sent.
  function send(i, plain) {
    const { start, end } = states[i].properties;
    const span = end - start;
    states[i].setNormalisedValue(span > 0 ? (plain - start) / span : 0);
  }

  PARAMS.forEach((p, i) => {
    const state = states[i];
    state.propertiesChangedEvent.addListener(() => {
      ready[i] = true;
      if (pending[i] !== undefined) {
        const v = pending[i];
        pending[i] = undefined;
        send(i, v);
      }
    });
    state.valueChangedEvent.addListener(() => {
      if (dragging[i]) return; // the user's hand wins over an echo or an automation write
      const v = state.getScaledValue();
      if (Math.abs(v - values[i]) <= 1e-6 * Math.max(1, Math.abs(v))) return; // our own value, echoed back as float32
      values[i] = v;
      notify(i);
    });
  });

  let polling = false;
  async function pollMeters() {
    if (polling) return;
    polling = true;
    try {
      const m = await getMeters();
      if (!m) return;
      meters = {
        peakL: m.peakL, peakR: m.peakR, voices: m.voices, tapeSpeed: m.tapeSpeed, wowNow: m.wowNow,
        dropoutNow: m.dropoutNow, trackingErrorNow: m.trackingErrorNow, cpu: m.cpu, loops: 0,
      };
      // CC83/84/82 move Age/Dream/Tracking inside the engine without touching the host parameter (a bounce stays
      // reproducible); show the new value on the control when the engine reports a change.
      const reported = [m.age, m.dream, m.tracking];
      CC_PARAMS.forEach((i, k) => {
        const v = reported[k];
        if (typeof v !== 'number') return;
        if (lastCc.has(i) && lastCc.get(i) !== v && !dragging[i] && values[i] !== v) {
          values[i] = v;
          notify(i);
        }
        lastCc.set(i, v);
      });
    } catch {
      /* the editor is closing: the next poll tries again */
    } finally {
      polling = false;
    }
  }
  // A gesture the page never closes (the pointer was released outside the window, the window lost focus, a handler threw)
  // would leave the parameter "being dragged": the DAW would keep it in touch mode and the UI would ignore its automation.
  function endGestureAt(index) {
    if (!dragging[index]) return;
    dragging[index] = false;
    if (gestureTimers[index] !== null) timers.clearTimeout?.(gestureTimers[index]);
    gestureTimers[index] = null;
    states[index].sliderDragEnded();
  }
  function armWatchdog(index) {
    if (!timers.setTimeout) return;
    if (gestureTimers[index] !== null) timers.clearTimeout?.(gestureTimers[index]);
    gestureTimers[index] = timers.setTimeout(() => endGestureAt(index), GESTURE_TIMEOUT_MS);
  }
  const releaseGestures = () => PARAMS.forEach((_, i) => endGestureAt(i));
  eventTarget?.addEventListener?.('pointerup', releaseGestures, true);
  eventTarget?.addEventListener?.('pointercancel', releaseGestures, true);
  eventTarget?.addEventListener?.('blur', releaseGestures);
  eventTarget?.addEventListener?.('pagehide', releaseGestures);

  const timer = pollMs > 0 ? timers.setInterval(pollMeters, pollMs) : null;

  juce.backend?.addEventListener('presetChanged', (e) => presetCb?.(e));

  return {
    // ----- Host interface -----
    setParam(index, plain) {
      const v = clampPlain(index, plain);
      values[index] = v;
      if (dragging[index]) armWatchdog(index); // still moving: the gesture is alive
      if (ready[index]) send(index, v);
      else pending[index] = v;
      notify(index);
    },
    getParam: (index) => values[index],
    onParamChange(cb) {
      listeners.add(cb);
      return () => listeners.delete(cb);
    },
    beginGesture(index) {
      if (dragging[index]) return;
      dragging[index] = true;
      states[index].sliderDragStarted();
      armWatchdog(index);
    },
    endGesture: endGestureAt,
    /** Ends every open gesture (also called on pointerup, pointercancel, blur and pagehide). */
    releaseGestures,
    noteOn: (note, vel) => quiet(noteFromUi(note, vel)),
    noteOff: (note) => quiet(noteFromUi(note, 0)),
    // MIDI controllers, bend and pressure arrive from the DAW; the plugin's UI has no such controls.
    cc() {},
    bend() {},
    pressure() {},
    meters: () => meters,
    // The plug-in answers {ok, error, ...}: a refusal (or a dead bridge) reaches the page's toast through onError.
    async loadPreset(obj) {
      for (let i = 0; i < PARAMS.length; i++) {
        values[i] = clampPlain(i, obj.values[i] ?? PARAMS[i].def);
        pending[i] = undefined;
      }
      for (let i = 0; i < PARAMS.length; i++) notify(i);
      const name = obj.name || 'the preset';
      try {
        const r = await loadPresetJson(serializePreset(obj.name ?? '', values));
        if (r && r.ok === false) errorCb?.(`The plug-in could not load ${name}: ${r.error || 'unknown error'}`);
      } catch (e) {
        errorCb?.(`The plug-in could not load ${name}: ${e?.message ?? e}`);
      }
    },
    savePreset: (name) => JSON.parse(serializePreset(name, values)),
    onError(cb) {
      errorCb = cb;
    },

    // ----- plugin extras -----
    isPlugin: true,
    running: true, // the DAW owns the audio engine
    start: () => Promise.resolve(),
    /** cb({name, file}) when the DAW selects one of the plugin's programs. */
    onPresetChange(cb) {
      presetCb = cb;
    },
    pollMeters,
    /** {presets:[{file, name, group}], current:{name, file}}: the factory list in program order and where the plugin stands. */
    factoryPresets: async () => {
      const r = await listFactoryPresets();
      return { presets: r?.presets ?? [], current: r?.current ?? {} };
    },
    dispose() {
      releaseGestures();
      eventTarget?.removeEventListener?.('pointerup', releaseGestures, true);
      eventTarget?.removeEventListener?.('pointercancel', releaseGestures, true);
      eventTarget?.removeEventListener?.('blur', releaseGestures);
      eventTarget?.removeEventListener?.('pagehide', releaseGestures);
      if (timer !== null) timers.clearInterval(timer);
    },
  };
}
