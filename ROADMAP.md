# Roadmap

The first release is the browser instrument and the Logic Audio Unit described in
[ARCHITECTURE.md](ARCHITECTURE.md). The features below come after it. Each will get its own design
and plan before any code is written.

## Planned

### Poly unison voice mode (2 to 4 stacked voices per note while playing chords)

*Chosen by the owner, 2026-12-16, when the three chord pads moved from Unison to Poly.*

A voice mode that stacks 2 to 4 voices per note while chords are played. Unison starts every voice on the newest key, so a unison preset is monophonic and cannot play a chord; this mode would give the thick unison sound polyphonically (8 voices shared, so 2 notes of 4 stacked voices, or 4 notes of 2).

- **Parameters:** a stack size (2 to 4) and the existing unison detune and spread, reused per note. Appended to `params/params.yaml`; off by default, so existing presets are unchanged.
- **Voice budget:** the stack size times the notes held must not exceed the 8 voices; the allocator steals the oldest note's whole stack, never half of one.
- **Determinism:** each stack member's random draws keyed by (variation, note-on grid position, note number, unison rank), as unison already does.
- **Presets:** the three chord pads could use it to regain their unison width with a chord held.
- **Group:** a preset using it plays chords, so it is Polyphonic; the group rule in `tools/check_presets.py` would learn the new mode then.

### Arpeggiator

*Requested by the owner, 2026-12-16. The first release's design listed it as a non-goal; it now moves here.*

An arpeggiator that turns held chords into rhythmic patterns before they reach the voices. It
suits pads through the tape and the Pulse gate, which is the instrument's 80s character.

- **Modes:** up, down, up-down, down-up, as played, random, and chord (repeats the whole chord on each step).
- **Range:** 1 to 4 octaves.
- **Rate:** tempo-synced from 1/1 to 1/32, with dotted and triplet values. It follows the host tempo
  in Logic and the tempo setting in the browser, like the echo and the Pulse.
- **Feel:** gate length, swing (shared with the Pulse's swing law), and per-step velocity: as played,
  or fixed.
- **Hold:** latch keeps the pattern running after the keys are released; it stops on the next new chord
  or when latch is switched off.
- **Placement:** between MIDI input and voice allocation. It works in every voice mode: poly, unison,
  and mono with legato and glide.

Constraints carried over from the engine:

- **Sample-exact and deterministic:** steps fall on the 16-sample control grid, aligned to the
  transport. A Logic bounce of an arpeggiated part is repeatable from any song position, like the rest
  of the engine.
- **Random mode:** draws from its own fixed stream in `core/dsp/rng.h`, keyed by Variation and
  transport position.
- **Parameters:** new parameters are appended to `params/params.yaml` (never reordered). Off by
  default, so existing presets and the init patch are unchanged.
- **Hosts:** the same in the browser app and the Audio Unit, with a new panel in the web UI. It also
  gets native/WASM parity variants and tests for step timing at any block size.
- **Presets:** a few factory presets that use it (arpeggiated pads and pulses).
