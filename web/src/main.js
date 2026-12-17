// Tapedream browser instrument: wires the Host, MIDI, keyboards, presets and the UI together.
import './style.css';
import workletUrl from './worklet.js?url';
import { PARAMS, PARAM_INDEX } from './generated/params.js';
import { createBrowserHost } from './browser-host.js';
import { createMidiInput } from './midi.js';
import { createKeyboard } from './keyboard.js';
import { createDeck } from './deck.js';
import { renderPanels } from './panels.js';
import { createPresetMemory, loadFactoryList, parsePreset, serializePreset } from './presets.js';
import { parseMidiFile } from './midi-file.js';

const memory = createPresetMemory();
// Inside the Audio Unit's WebView JUCE defines window.__JUCE__ before the page loads; the browser has none. The JUCE
// frontend module is imported only there: it defines window.__JUCE__ itself when it is missing.
const inPlugin = typeof window.__JUCE__ !== 'undefined';
let host;
if (inPlugin) {
  // Dynamic imports, so the browser build never loads (or ships to the page) the plugin-only modules.
  const juce = await import('./vendored/juce/index.js');
  const { createJuceHost } = await import('./juce-host.js');
  host = createJuceHost({ getSliderState: juce.getSliderState, getNativeFunction: juce.getNativeFunction, backend: window.__JUCE__.backend });
  document.documentElement.classList.add('plugin');
} else {
  host = createBrowserHost({ wasmUrl: 'tapedream.wasm', workletUrl });
}
const $ = (sel, root = document) => root.querySelector(sel);
const el = (tag, cls, text) => {
  const n = document.createElement(tag);
  if (cls) n.className = cls;
  if (text !== undefined) n.textContent = text;
  return n;
};

const PHRASES = [
  ['chord_pad', 'Chord pad'], ['melody', 'Melody'], ['bass', 'Bass line'], ['stabs', 'Stabs'],
  ['sweep_age', 'Age sweep'], ['tape_stop', 'Tape stop'], ['messy', 'Messy playing'],
];
// test-midi/jazz/*.mid, written by tools/make_test_midi.py (84 BPM, whole 4/4 bars, so each loops on the bar line)
const JAZZ_PHRASES = [
  ['ii-v-i-major', 'ii-V-I major'], ['ii-v-i-minor', 'ii-V-i minor'], ['turnaround', 'I-vi-ii-V turnaround'],
  ['iii-vi-ii-v-i', 'iii-VI-ii-V-I'], ['blues-in-f', 'Jazz blues in F'], ['fourths-cycle', 'Fourths cycle'],
  ['tritone-sub', 'Tritone substitution'], ['quartal-dorian', 'Quartal Dorian vamp'],
];
const HOME_URL = 'https://www.geoffmyers.com';
// A house outline, drawn as a stroke (no fill) beside the GitHub mark.
const HOME_PATH = 'M1.8 8.1 8 2.4l6.2 5.7M3.4 7v7h3.3v-3.8h2.6V14h3.3V7';
const GITHUB_PATH = 'M8 0C3.58 0 0 3.58 0 8c0 3.54 2.29 6.53 5.47 7.59.4.07.55-.17.55-.38 0-.19-.01-.82-.01-1.49-2.01.37-2.53-.49-2.69-.94-.09-.23-.48-.94-.82-1.13-.28-.15-.68-.52-.01-.53.63-.01 1.08.58 1.23.82.72 1.21 1.87.87 2.33.66.07-.52.28-.87.51-1.07-1.78-.2-3.64-.89-3.64-3.95 0-.87.31-1.59.82-2.15-.08-.2-.36-1.02.08-2.12 0 0 .67-.21 2.2.82.64-.18 1.32-.27 2-.27.68 0 1.36.09 2 .27 1.53-1.04 2.2-.82 2.2-.82.44 1.1.16 1.92.08 2.12.51.56.82 1.27.82 2.15 0 3.07-1.87 3.75-3.65 3.95.29.25.54.73.54 1.48 0 1.07-.01 1.93-.01 2.2 0 .21.15.46.55.38A8.013 8.013 0 0016 8c0-4.42-3.58-8-8-8z';

// ---------------------------------------------------------------- page skeleton
const app = $('#app');
app.innerHTML = `
  <svg width="0" height="0" class="defs" aria-hidden="true"><defs><radialGradient id="knobgrad" cx="38%" cy="30%" r="80%"><stop offset="0" stop-color="#5a4635"/><stop offset="0.55" stop-color="#2a1f16"/><stop offset="1" stop-color="#120c08"/></radialGradient></defs></svg>
  <div class="overlay" id="overlay" role="dialog" aria-modal="true" aria-labelledby="ov-title">
    <div class="overlay-card">
      <h1 id="ov-title">Tapedream</h1>
      <p>A warm analog synth played through a worn-out tape.</p>
      <button type="button" id="start" class="start-btn">Click to start</button>
      <p class="overlay-note" id="ov-note">This starts the audio engine. Connect a MIDI keyboard first if you have one.</p>
    </div>
  </div>
  <header class="top">
    <div class="brandrow">
      <h1 class="brand">Tapedream</h1>
      <a class="homelink" href="${HOME_URL}" target="_blank" rel="noopener" title="geoffmyers.com" aria-label="Geoff Myers, geoffmyers.com home page">
        <svg viewBox="0 0 16 16" width="20" height="20" aria-hidden="true"><path fill="none" stroke="currentColor" stroke-width="1.4" stroke-linecap="round" stroke-linejoin="round" d="${HOME_PATH}"/></svg></a>
    </div>
    <div class="bar" id="presetbar" role="group" aria-label="Presets"></div>
    <div class="bar" id="sessionbar" role="group" aria-label="Session"></div>
  </header>
  <main class="stage">
    <section class="hero" id="hero" aria-label="Age, Dream and tape"></section>
    <div class="grid" id="grid"></div>
  </main>
  <div class="dock" id="dock"></div>
  <footer class="foot">
    <a href="https://github.com/geoffmyers/tapedream" target="_blank" rel="noopener">
      <svg viewBox="0 0 16 16" width="18" height="18" aria-hidden="true"><path fill="currentColor" d="${GITHUB_PATH}"/></svg>
      <span>View source on GitHub</span></a>
    <span class="built-by">Built by <a href="${HOME_URL}" target="_blank" rel="noopener">Geoff Myers</a></span>
    <span class="foot-note">Keys: A W S E D F T G Y H U J K play C to C, O L P ; carry on, Z and X shift the octave.</span>
  </footer>
  <div class="paused" id="paused" role="status" aria-live="polite" hidden>Audio paused. Tap to resume.</div>
  <div class="toast" id="toast" role="status" aria-live="polite"></div>`;

const toastEl = $('#toast');
let toastTimer = 0;
function toast(msg, isError = false) {
  toastEl.textContent = msg;
  toastEl.classList.toggle('error', isError);
  toastEl.classList.add('show');
  clearTimeout(toastTimer);
  toastTimer = setTimeout(() => toastEl.classList.remove('show'), isError ? 7000 : 3500);
}

// ---------------------------------------------------------------- panels, deck, hero
const { controls, hero: heroControls, performance: perfPanel } = renderPanels($('#grid'), host);
const deck = createDeck(host);
const heroEl = $('#hero');
const deckWrap = el('div', 'deck-wrap');
deckWrap.append(deck.el);

const variationIdx = PARAM_INDEX.variation;
const varBox = el('div', 'variation');
const varLabel = el('label', 'ctl-label', 'Variation');
const varInput = el('input');
varInput.type = 'number';
varInput.min = '0';
varInput.max = '999';
varInput.step = '1';
varInput.id = 'variation';
varLabel.htmlFor = 'variation';
const dice = el('button', 'dice');
dice.type = 'button';
dice.title = 'Roll a new variation (reseeds every random process)';
dice.setAttribute('aria-label', 'Roll a new variation');
dice.innerHTML = '<svg viewBox="0 0 24 24" width="22" height="22" aria-hidden="true"><rect x="3" y="3" width="18" height="18" rx="4" fill="none" stroke="currentColor" stroke-width="1.8"/><circle cx="8.5" cy="8.5" r="1.6" fill="currentColor"/><circle cx="15.5" cy="8.5" r="1.6" fill="currentColor"/><circle cx="12" cy="12" r="1.6" fill="currentColor"/><circle cx="8.5" cy="15.5" r="1.6" fill="currentColor"/><circle cx="15.5" cy="15.5" r="1.6" fill="currentColor"/></svg>';
const setVariation = (v) => {
  const n = Math.max(0, Math.min(999, Math.round(Number(v) || 0)));
  host.setParam(variationIdx, n);
  varInput.value = String(n);
};
varInput.value = String(host.getParam(variationIdx));
varInput.addEventListener('change', () => setVariation(varInput.value));
dice.addEventListener('click', () => setVariation(Math.floor(Math.random() * 1000)));
varBox.append(varLabel, varInput, dice);
deckWrap.append(varBox);

heroEl.append(heroControls, deckWrap);
$('#grid').prepend(perfPanel);
controls.set(variationIdx, { set: (v) => { varInput.value = String(Math.round(v)); } });

host.onParamChange((i, v) => {
  controls.get(i)?.set(v);
  if (i === PARAM_INDEX.age) deck.setAge(v);
});
deck.setAge(host.getParam(PARAM_INDEX.age));

// ---------------------------------------------------------------- presets
const presetBar = $('#presetbar');
const presetSel = el('select');
presetSel.id = 'preset';
presetSel.setAttribute('aria-label', 'Preset');
const prevBtn = el('button', 'btn', '\u2039');
prevBtn.type = 'button';
prevBtn.title = 'Previous preset';
prevBtn.setAttribute('aria-label', 'Previous preset');
const nextBtn = el('button', 'btn', '\u203a');
nextBtn.type = 'button';
nextBtn.title = 'Next preset';
nextBtn.setAttribute('aria-label', 'Next preset');
const nameInput = el('input', 'name-input');
nameInput.type = 'text';
nameInput.value = 'Init';
nameInput.readOnly = inPlugin; // the DAW owns the project's state; programs are named by the factory list
nameInput.maxLength = 60;
nameInput.setAttribute('aria-label', 'Preset name for saving');
const saveBtn = el('button', 'btn wide-btn', 'Save to file');
saveBtn.type = 'button';
const loadBtn = el('button', 'btn wide-btn', 'Load from file');
loadBtn.type = 'button';
const fileInput = el('input');
fileInput.type = 'file';
fileInput.accept = '.json,application/json';
fileInput.hidden = true;
// Files are the browser's way to keep a preset; in the plugin the DAW saves the state and the factory list is the library.
presetBar.append(prevBtn, presetSel, nextBtn, nameInput, ...(inPlugin ? [] : [saveBtn, loadBtn, fileInput]));

let factory = [];
let currentFile = '';
function applyPreset(text, label) {
  const parsed = parsePreset(text);
  if (parsed.error) {
    toast(`That file is not a preset: ${parsed.error}`, true);
    return false;
  }
  host.loadPreset(parsed);
  const name = parsed.name || label;
  nameInput.value = name;
  deck.setName(name);
  varInput.value = String(host.getParam(variationIdx));
  const notes = [];
  if (parsed.ignored.length) notes.push(`${parsed.ignored.length} unknown setting${parsed.ignored.length === 1 ? '' : 's'} ignored`);
  if (parsed.warnings.length) notes.push(parsed.warnings.join('; '));
  toast(notes.length ? `Loaded ${name} (${notes.join('; ')})` : `Loaded ${name}`);
  return true;
}
let presetRequest = 0; // a newer choice makes an older, slower fetch irrelevant
async function loadFactory(file) {
  const mine = ++presetRequest;
  try {
    const res = await fetch(`presets/${file}`);
    if (!res.ok) throw new Error(`${res.status}`);
    const text = await res.text();
    if (mine !== presetRequest) return;
    if (applyPreset(text, file)) {
      currentFile = file;
      presetSel.value = file;
      memory.set('lastPreset', file);
    } else {
      presetSel.value = currentFile; // the file was not a preset: the list goes back to what is loaded
    }
  } catch (e) {
    if (mine !== presetRequest) return;
    presetSel.value = currentFile; // the select shows what is really loaded, not the preset that failed
    toast(`Could not load preset ${file}: ${e.message}`, true);
  }
}
// Init first and outside any group, then one optgroup per group in the index's order (Polyphonic, Monophonic). Inside a
// group the entries are already sorted by category then name; each shows "Category · Name" so the category is visible
// without a third level of menu.
function fillPresetList() {
  presetSel.textContent = '';
  const groups = new Map();
  const option = (p, text) => {
    const o = el('option', '', text);
    o.value = p.file;
    return o;
  };
  for (const p of factory) {
    if (!p.group || p.group === 'Init') {
      presetSel.append(option(p, p.name));
      continue;
    }
    if (!groups.has(p.group)) groups.set(p.group, []);
    groups.get(p.group).push(p);
  }
  for (const [g, list] of groups) {
    const og = el('optgroup');
    og.label = g;
    for (const p of list) og.append(option(p, p.category ? `${p.category} \u00b7 ${p.name}` : p.name));
    presetSel.append(og);
  }
}
presetSel.addEventListener('change', () => loadFactory(presetSel.value));
const step = (d) => {
  if (!factory.length) return;
  const i = Math.max(0, factory.findIndex((p) => p.file === currentFile));
  loadFactory(factory[(i + d + factory.length) % factory.length].file);
};
prevBtn.addEventListener('click', () => step(-1));
nextBtn.addEventListener('click', () => step(1));
nameInput.addEventListener('input', () => deck.setName(nameInput.value || 'Untitled'));
saveBtn.addEventListener('click', () => {
  const name = nameInput.value.trim() || 'Untitled';
  const blob = new Blob([serializePreset(name, PARAMS.map((p) => host.getParam(p.index)))], { type: 'application/json' });
  const a = el('a');
  a.href = URL.createObjectURL(blob);
  a.download = `${name.toLowerCase().replace(/[^a-z0-9]+/g, '-').replace(/^-|-$/g, '') || 'preset'}.json`;
  document.body.append(a);
  a.click();
  a.remove();
  setTimeout(() => URL.revokeObjectURL(a.href), 1000);
  toast(`Saved ${a.download}`);
});
loadBtn.addEventListener('click', () => fileInput.click());
const MAX_PRESET_BYTES = 1024 * 1024; // a preset is a few kilobytes: refuse anything absurd before reading it
fileInput.addEventListener('change', async () => {
  const f = fileInput.files?.[0];
  fileInput.value = '';
  if (!f) return;
  try {
    if (f.size > MAX_PRESET_BYTES) throw new Error('the file is larger than 1 MB');
    if (applyPreset(await f.text(), f.name.replace(/\.json$/i, ''))) {
      currentFile = '';
      memory.set('lastPreset', '');
    }
  } catch (e) {
    toast(`Could not load ${f.name}: ${e.message}`, true);
  }
});

// ---------------------------------------------------------------- session bar: tempo, MIDI, test phrase, meters
const session = $('#sessionbar');
const group = (title, ...kids) => {
  const g = el('div', 'bar-group');
  if (title) g.append(el('span', 'bar-title', title));
  g.append(...kids);
  return g;
};

const bpmInput = el('input', 'num');
bpmInput.type = 'number';
bpmInput.min = '30';
bpmInput.max = '300';
bpmInput.step = '1';
bpmInput.value = '120';
bpmInput.setAttribute('aria-label', 'Tempo in beats per minute');
const tapBtn = el('button', 'btn', 'Tap');
tapBtn.type = 'button';
const setBpm = (v) => {
  const n = Math.max(30, Math.min(300, Number(v) || 120));
  bpmInput.value = String(Math.round(n * 10) / 10);
  host.setBpm(n);
};
bpmInput.addEventListener('change', () => setBpm(bpmInput.value));
let taps = [];
tapBtn.addEventListener('click', () => {
  const now = performance.now();
  if (taps.length && now - taps.at(-1) > 2000) taps = [];
  taps.push(now);
  taps = taps.slice(-5);
  if (taps.length >= 2) setBpm(60000 / ((taps.at(-1) - taps[0]) / (taps.length - 1)));
});

const midiSel = el('select');
midiSel.setAttribute('aria-label', 'MIDI input device');
const chanSel = el('select');
chanSel.setAttribute('aria-label', 'MIDI channel');
chanSel.append(Object.assign(el('option', '', 'All channels'), { value: '0' }));
for (let c = 1; c <= 16; c++) chanSel.append(Object.assign(el('option', '', `Channel ${c}`), { value: String(c) }));
const midiNote = el('span', 'midi-note', '');

const phraseSel = el('select');
phraseSel.setAttribute('aria-label', 'Test phrase');
for (const [f, n] of PHRASES) phraseSel.append(Object.assign(el('option', '', n), { value: f }));
const jazzGroup = el('optgroup');
jazzGroup.label = 'Jazz';
for (const [f, n] of JAZZ_PHRASES) jazzGroup.append(Object.assign(el('option', '', n), { value: `jazz/${f}` }));
phraseSel.append(jazzGroup);
const playBtn = el('button', 'btn', 'Play');
playBtn.type = 'button';
const stopBtn = el('button', 'btn', 'Stop');
stopBtn.type = 'button';

const meterBox = el('div', 'meters');
meterBox.innerHTML = `
  <div class="meter" title="Output level"><span class="m-name">L</span><div class="m-track"><div class="m-fill" id="mL"></div></div></div>
  <div class="meter" title="Output level"><span class="m-name">R</span><div class="m-track"><div class="m-fill" id="mR"></div></div></div>
  <div class="meter cpu" title="Share of the audio quantum the engine uses"><span class="m-name">CPU</span><div class="m-track"><div class="m-fill" id="mC"></div></div><span class="m-num" id="mCn">0 %</span></div>
  <div class="m-voices" title="Sounding voices"><span id="mV">0</span> voices</div>`;
// The plugin takes tempo, MIDI and playback from the DAW: only the meters stay.
session.append(
  ...(inPlugin ? [] : [
    group('Tempo', bpmInput, tapBtn),
    group('MIDI', midiSel, chanSel, midiNote),
    group('Test phrase', phraseSel, playBtn, stopBtn),
  ]),
  meterBox,
);

// ---------------------------------------------------------------- keyboard dock + MIDI
const lit = (note, on) => keyboard.setActive(note, on);
const keyboard = createKeyboard({
  onNoteOn: (n, v) => host.noteOn(n, v),
  onNoteOff: (n) => host.noteOff(n),
});
const dock = $('#dock');
dock.append(keyboard.element);
const octaveLabel = el('div', 'octave');
const octDown = el('button', 'btn', 'Z \u2212');
const octUp = el('button', 'btn', '+ X');
octDown.type = 'button';
octUp.type = 'button';
octDown.title = 'Octave down';
octUp.title = 'Octave up';
octDown.addEventListener('click', () => keyboard.shiftOctave(-1));
octUp.addEventListener('click', () => keyboard.shiftOctave(1));
octaveLabel.append(octDown, octUp);
dock.prepend(octaveLabel);

const midi = createMidiInput({
  onMessage(m) {
    switch (m.type) {
      case 'noteOn': host.noteOn(m.note, m.velocity); lit(m.note, true); break;
      case 'noteOff': host.noteOff(m.note); lit(m.note, false); break;
      case 'cc': host.cc(m.cc, m.value); break;
      case 'pitchBend': host.bend(m.value); break;
      case 'pressure': host.pressure(m.value); break;
      default: break;
    }
  },
  onDevices(list) {
    if (midiSel.options.length && list.length < midiSel.options.length - 1) releaseHeldNotes(); // a device went away mid-note
    const want = memory.get('midiDevice') || 'all';
    midiSel.textContent = '';
    midiSel.append(Object.assign(el('option', '', list.length ? 'All MIDI inputs' : 'No MIDI input found'), { value: 'all' }));
    for (const d of list) midiSel.append(Object.assign(el('option', '', d.name), { value: d.id }));
    const keep = list.some((d) => d.id === want) ? want : 'all';
    midiSel.value = keep;
    midi.selectDevice(keep);
  },
});
// Notes held when the source changes (another device or channel, a cable pulled) would never get their note-off.
const releaseHeldNotes = () => { host.allNotesOff?.(); keyboard.clearActive(); };
midiSel.addEventListener('change', () => {
  releaseHeldNotes();
  midi.selectDevice(midiSel.value);
  memory.set('midiDevice', midiSel.value);
});
chanSel.addEventListener('change', () => { releaseHeldNotes(); midi.setChannel(Number(chanSel.value)); });
const savedChan = memory.get('midiChannel');
if (savedChan) {
  chanSel.value = savedChan;
  midi.setChannel(Number(savedChan));
}
chanSel.addEventListener('change', () => memory.set('midiChannel', chanSel.value));

// ---------------------------------------------------------------- test phrases
let phraseLooping = false;
let phrasePlaying = ''; // the phrase the worklet is looping now ('' when none)
let phraseRequest = 0; // Stop (or a newer Play) invalidates a phrase still being fetched
async function playPhrase() {
  if (!host.running) {
    phraseLooping = false;
    return toast('Start the audio first.', true);
  }
  const mine = ++phraseRequest;
  const name = phraseSel.value;
  phraseLooping = true; // set now, so choosing another phrase during this fetch takes effect
  try {
    const res = await fetch(`test-midi/${name}.mid`);
    if (!res.ok) throw new Error(`${res.status}`);
    const bytes = new Uint8Array(await res.arrayBuffer());
    if (mine !== phraseRequest) return;
    const file = parseMidiFile(bytes);
    // The phrase plays at the tempo it was written for (the jazz files are 84 BPM), so its bars loop without a gap and the
    // tempo-synced echo and Pulse follow it. The field stays editable: a later change applies from the next pass.
    setBpm(file.bpm);
    host.playPhrase(file.events, { loop: true });
    phrasePlaying = name;
  } catch (e) {
    toast(`Could not play the phrase: ${e.message}`, true);
    if (mine !== phraseRequest) return;
    if (phrasePlaying) phraseSel.value = phrasePlaying; // the old phrase keeps looping
    else phraseLooping = false;
  }
}
const stopLoop = () => { phraseLooping = false; phrasePlaying = ''; phraseRequest++; };
playBtn.addEventListener('click', playPhrase);
stopBtn.addEventListener('click', () => { stopLoop(); host.stopPhrase(); keyboard.clearActive(); });
phraseSel.addEventListener('change', () => { if (phraseLooping) playPhrase(); }); // another phrase restarts the loop with it

// ---------------------------------------------------------------- meters loop
const mL = $('#mL');
const mR = $('#mR');
const mC = $('#mC');
const mCn = $('#mCn');
const mV = $('#mV');
let dispL = 0;
let dispR = 0;
const level = (peak) => (peak <= 0.001 ? 0 : Math.max(0, Math.min(1, 1 + (20 * Math.log10(peak)) / 60)));
// The meters redraw about 30 times a second, and only the values that changed are written to the page.
const METER_FRAME_MS = 33;
let lastMeterDraw = 0;
const shown = { l: '', r: '', c: '', cn: '', v: '', clipL: false, clipR: false, hot: false };
const setText = (node, key, text) => { if (shown[key] !== text) { shown[key] = text; node.textContent = text; } };
const setWidth = (node, key, text) => { if (shown[key] !== text) { shown[key] = text; node.style.width = text; } };
function tick(now) {
  if (phraseLooping && !host.running) { stopLoop(); host.stopPhrase(); } // the audio stopped: nothing is looping any more
  if (now - lastMeterDraw >= METER_FRAME_MS) {
    lastMeterDraw = now;
    const m = host.meters();
    dispL = Math.max(level(m.peakL), dispL - 0.012 * 2);
    dispR = Math.max(level(m.peakR), dispR - 0.012 * 2);
    setWidth(mL, 'l', `${(dispL * 100).toFixed(1)}%`);
    setWidth(mR, 'r', `${(dispR * 100).toFixed(1)}%`);
    if (shown.clipL !== m.peakL >= 1) mL.classList.toggle('clip', (shown.clipL = m.peakL >= 1));
    if (shown.clipR !== m.peakR >= 1) mR.classList.toggle('clip', (shown.clipR = m.peakR >= 1));
    const cpu = Math.max(0, Math.min(1, m.cpu));
    setWidth(mC, 'c', `${(cpu * 100).toFixed(0)}%`);
    if (shown.hot !== cpu > 0.7) mC.classList.toggle('hot', (shown.hot = cpu > 0.7));
    setText(mCn, 'cn', `${Math.round(cpu * 100)} %`);
    setText(mV, 'v', String(Math.round(m.voices)));
  }
  requestAnimationFrame(tick);
}
requestAnimationFrame(tick);

host.onError((msg) => toast(msg, true));

// ---------------------------------------------------------------- audio paused (a call, the lock screen, a route change)
// The browser suspends or interrupts the context; only a user gesture (or coming back to the page) may resume it.
const pausedBanner = $('#paused');
let started = inPlugin;
const showPaused = () => { pausedBanner.hidden = !started || host.running; };
host.onRunningChange?.(showPaused);
const wake = () => { if (started && !host.running) host.resume?.(); showPaused(); };
window.addEventListener('pointerdown', wake, true);
window.addEventListener('keydown', wake, true);
document.addEventListener('visibilitychange', () => { if (!document.hidden) wake(); });

// ---------------------------------------------------------------- start overlay
const overlay = $('#overlay');
// The page behind the start card is not reachable (focus, keys, screen readers) until the audio has started.
const INERT_BEHIND_OVERLAY = ['.top', '.stage', '.dock', '.foot'];
if (!inPlugin) for (const sel of INERT_BEHIND_OVERLAY) $(sel)?.setAttribute('inert', '');
const startBtn = $('#start');
startBtn.addEventListener('click', async () => {
  startBtn.disabled = true;
  startBtn.textContent = 'Starting\u2026';
  try {
    await host.start();
    started = true;
    overlay.remove();
    for (const sel of INERT_BEHIND_OVERLAY) $(sel)?.removeAttribute('inert');
    const r = await midi.start();
    midiNote.textContent = r.ok ? '' : 'Web MIDI is unavailable here; use the computer keys.';
    if (!r.ok) midiSel.replaceChildren(Object.assign(el('option', '', 'No MIDI access'), { value: 'all' }));
  } catch (e) {
    startBtn.disabled = false;
    startBtn.textContent = 'Click to start';
    $('#ov-note').textContent = `Audio did not start: ${e.message} Check the browser's sound permission, then click again.`;
    $('#ov-note').classList.add('error');
  }
});
if (inPlugin) overlay.remove(); // the DAW starts the audio
else startBtn.focus();

// The DAW selected one of the plugin's programs: show its name and place the list on it.
host.onPresetChange?.(({ name, file }) => {
  nameInput.value = name;
  deck.setName(name);
  if (file && factory.some((p) => p.file === file)) {
    currentFile = file;
    presetSel.value = file;
  }
  varInput.value = String(host.getParam(variationIdx));
});

// ---------------------------------------------------------------- boot: presets
(async () => {
  if (inPlugin) {
    // The project's own state is already loaded: opening the editor never changes a sound. Show where it stands.
    const r = await host.factoryPresets();
    factory = r.presets;
    fillPresetList();
    const cur = r.current ?? {};
    nameInput.value = cur.name || 'Init';
    deck.setName(nameInput.value);
    if (cur.file) {
      currentFile = cur.file;
      presetSel.value = cur.file;
    }
    return;
  }
  factory = await loadFactoryList();
  fillPresetList();
  if (!factory.length) {
    toast('No factory presets found: starting from the defaults.', true);
    return;
  }
  const last = memory.get('lastPreset');
  const first = factory.find((p) => p.file === last) ?? factory.find((p) => p.file === 'init.json') ?? factory[0];
  await loadFactory(first.file);
})();

window.__tapedream = { host, midi, keyboard, controls };
