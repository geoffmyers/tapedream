# Changelog

Release notes are written by hand from this file. Newest first.

## Unreleased

- **Live in the browser.** The browser app is now hosted at https://tapedream.geoffmyers.com, so it plays with nothing to install. It is deployed from the repository on every change to the engine or the web app.
- **Links.** A home icon in the header and a "Built by Geoff Myers" line in the footer link to www.geoffmyers.com.

## 0.1.0

First release: a warm 80s analog polyphonic synthesizer, played through a worn-out tape.

- **Browser instrument.** Runs in any current desktop browser (WebAssembly in an AudioWorklet). Play it with the on-screen keyboard, the computer keys or a Web MIDI keyboard, try the test phrases, and load or save presets as files.
- **Logic Pro Audio Unit** (Apple silicon). The same engine as an instrument plug-in, with a Standalone app. These builds are not signed with an Apple Developer ID and not notarised: see the install notes for the one-time Gatekeeper step.
- **Two macros do most of the work.** Age is how worn the tape is; Dream is how washed-out the sound gets.
- **A full voice.** Two oscillators, filter, filter and amp envelopes, two LFOs, a mod matrix and a Pulse gate.
- **Tape and effects.** Chorus, tape echo (including a three-head mode), reverb with freeze, and tape damage: wow, flutter, drift, dropouts (off by default), high-frequency loss, VHS-style tracking errors and tape stop.
- **Presets.** An Init preset and twenty factory presets across ambient, bass, dub, keys, leads, pads, pulses and textures, in two groups (15 Polyphonic and 5 Monophonic, by voice mode; the three chord pads Frozen Lake, Glass Horizon and Velvet Hour are polyphonic, so a held chord sounds as a chord), plus eight jazz and seven utility test phrases in the browser app. Presets store values by permanent parameter id, so they keep working as the synth grows.
- **Fast.** Eight voices with every effect at maximum use under 10 % of one Apple M1 core.
- **Deterministic.** The same notes give the same audio on every host and at any block size.
- **Fixed MIDI map.** CC1 mod wheel, CC64 sustain, channel pressure to cutoff, pitch bend, CC80 Tape Stop, CC81 Freeze, CC82 Tracking, CC83 Age, CC84 Dream, CC120 and CC123 all notes off.
- **Audio Unit state.** A saved Logic project reopens with exactly the same sound, and Age, Dream and Tracking can be automated.
