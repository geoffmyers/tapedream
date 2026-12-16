// Computer-keyboard piano plus a clickable on-screen keyboard (two octaves, follows the octave shift).

// Physical key (KeyboardEvent.code, so it works on any layout) -> semitones above the base C.
const KEY_SEMITONES = {
  KeyA: 0, KeyW: 1, KeyS: 2, KeyE: 3, KeyD: 4, KeyF: 5, KeyT: 6, KeyG: 7, KeyY: 8, KeyH: 9, KeyU: 10, KeyJ: 11, KeyK: 12,
  KeyO: 13, KeyL: 14, KeyP: 15, Semicolon: 16,
};
const BASE_NOTE = 60; // C4
const WHITE = [0, 2, 4, 5, 7, 9, 11];
const BLACK_AFTER = { 0: 1, 2: 3, 5: 6, 7: 8, 9: 10 }; // white semitone -> the black key above it
const NOTE_NAMES = ['C', 'C#', 'D', 'D#', 'E', 'F', 'F#', 'G', 'G#', 'A', 'A#', 'B'];

/** @param {{onNoteOn:(note:number,vel:number)=>void, onNoteOff:(note:number)=>void, onOctave?:(shift:number)=>void}} cb */
export function createKeyboard({ onNoteOn, onNoteOff, onOctave }) {
  let shift = 0;
  const held = new Map(); // key code -> note that key started (so an octave change cannot strand a note)
  const pointerNotes = new Map(); // pointerId -> note
  const lit = new Map(); // note -> count of sources holding it
  const el = document.createElement('div');
  el.className = 'keys';
  el.setAttribute('role', 'group');
  el.setAttribute('aria-label', 'On-screen keyboard');
  const keyEls = new Map();

  const base = () => BASE_NOTE + 12 * shift;

  function render() {
    el.textContent = '';
    keyEls.clear();
    const b = base();
    for (let oct = 0; oct < 2; oct++) {
      WHITE.forEach((semi, wi) => {
        const note = b + oct * 12 + semi;
        const white = document.createElement('button');
        white.type = 'button';
        white.className = 'key white';
        white.dataset.note = String(note);
        white.tabIndex = -1;
        white.setAttribute('aria-label', `${NOTE_NAMES[semi]}${Math.floor(note / 12) - 1}`);
        if (semi === 0) {
          const lab = document.createElement('span');
          lab.textContent = `C${Math.floor(note / 12) - 1}`;
          white.append(lab);
        }
        el.append(white);
        keyEls.set(note, white);
        if (BLACK_AFTER[semi] !== undefined) {
          const bn = b + oct * 12 + BLACK_AFTER[semi];
          const black = document.createElement('button');
          black.type = 'button';
          black.className = 'key black';
          black.dataset.note = String(bn);
          black.tabIndex = -1;
          black.setAttribute('aria-label', `${NOTE_NAMES[BLACK_AFTER[semi]]}${Math.floor(bn / 12) - 1}`);
          black.style.left = `calc(${(oct * 7 + wi + 1) / 14 * 100}% - var(--black-w) / 2)`;
          el.append(black);
          keyEls.set(bn, black);
        }
      });
    }
    for (const note of lit.keys()) keyEls.get(note)?.classList.add('down');
  }

  function light(note, on) {
    const n = (lit.get(note) ?? 0) + (on ? 1 : -1);
    if (n > 0) lit.set(note, n);
    else lit.delete(note);
    keyEls.get(note)?.classList.toggle('down', n > 0);
  }

  const start = (note, vel = 100) => {
    light(note, true);
    onNoteOn(note, vel);
  };
  const stop = (note) => {
    light(note, false);
    onNoteOff(note);
  };

  // On-screen keys: pointer events cover mouse and touch; velocity follows how low on the key you press.
  el.addEventListener('pointerdown', (e) => {
    const k = e.target.closest?.('.key');
    if (!k) return;
    e.preventDefault();
    const r = k.getBoundingClientRect();
    const vel = Math.round(48 + 79 * Math.min(1, Math.max(0, (e.clientY - r.top) / r.height)));
    const note = Number(k.dataset.note);
    pointerNotes.set(e.pointerId, note);
    el.setPointerCapture?.(e.pointerId);
    start(note, vel);
  });
  const release = (e) => {
    const note = pointerNotes.get(e.pointerId);
    if (note === undefined) return;
    pointerNotes.delete(e.pointerId);
    stop(note);
  };
  el.addEventListener('pointerup', release);
  el.addEventListener('pointercancel', release);
  // A click that no pointer made (assistive technology or a script activating the key button, detail 0) plays a short note.
  el.addEventListener('click', (e) => {
    const k = e.target.closest?.('.key');
    if (!k || e.detail !== 0) return;
    const note = Number(k.dataset.note);
    start(note, 100);
    setTimeout(() => stop(note), 400);
  });

  const typing = (t) => t instanceof HTMLElement && (t.isContentEditable || /^(INPUT|SELECT|TEXTAREA)$/.test(t.tagName));

  function setShift(s) {
    shift = Math.max(-3, Math.min(3, s));
    render();
    onOctave?.(shift);
  }

  function keydown(e) {
    if (e.ctrlKey || e.metaKey || e.altKey || typing(e.target)) return;
    if (e.code === 'KeyZ' || e.code === 'KeyX') {
      if (!e.repeat) setShift(shift + (e.code === 'KeyX' ? 1 : -1));
      return;
    }
    const semi = KEY_SEMITONES[e.code];
    if (semi === undefined) return;
    e.preventDefault();
    if (e.repeat || held.has(e.code)) return;
    const note = base() + semi;
    held.set(e.code, note);
    start(note, 100);
  }
  function keyup(e) {
    const note = held.get(e.code);
    if (note === undefined) return;
    held.delete(e.code);
    stop(note);
  }
  function blur() {
    for (const note of held.values()) stop(note);
    held.clear();
    for (const note of pointerNotes.values()) stop(note);
    pointerNotes.clear();
  }

  window.addEventListener('keydown', keydown);
  window.addEventListener('keyup', keyup);
  window.addEventListener('blur', blur);
  render();

  return {
    element: el,
    get octave() {
      return shift;
    },
    /** Lights a key that is played from elsewhere (MIDI hardware, a test phrase). */
    setActive(note, on) {
      light(note, on);
    },
    clearActive() {
      lit.clear();
      keyEls.forEach((k) => k.classList.remove('down'));
    },
    shiftOctave: (d) => setShift(shift + d),
  };
}
