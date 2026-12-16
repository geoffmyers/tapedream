#!/usr/bin/env bash
# Native <-> WASM parity: renders every test-midi/*.mid x (presets/init.json + presets/factory/**/*.json)
# with tapedream-render (block 512) and web/tools/render-wasm.mjs (block 128), then runs
# tapedream-compare (peak < -80 dBFS, RMS < -100 dBFS). Extra variants cover macro/tape settings and
# other sample rates. Exits non-zero on any failure. A failure is a real non-determinism bug (libm leak,
# FMA contraction, uninitialised state): never loosen the tolerance.
#
# Needs web/public/tapedream.wasm (bash web/build-wasm.sh) and a built tapedream-render/-compare
# (cmake --build build); BUILD_DIR overrides the build directory.
# Usage: tools/parity.sh [--quick] [--skip-if-no-wasm]
#   --quick            init preset x 48 kHz only, no variants
#   --skip-if-no-wasm  exit 77 (CTest "skipped") instead of 1 when the wasm has not been built
set -uo pipefail

PROJECT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD="${BUILD_DIR:-$PROJECT/build}"
RENDER="$BUILD/tapedream-render"
COMPARE="$BUILD/tapedream-compare"
WASM="$PROJECT/web/public/tapedream.wasm"
NODE_RENDER="$PROJECT/web/tools/render-wasm.mjs"
QUICK=0
SKIP_NO_WASM=0
for arg in "$@"; do
    case "$arg" in
        --quick) QUICK=1 ;;
        --skip-if-no-wasm) SKIP_NO_WASM=1 ;;
        *) echo "parity: unknown argument '$arg'" >&2; exit 2 ;;
    esac
done

if [[ ! -f "$WASM" ]]; then
    if [[ $SKIP_NO_WASM -eq 1 ]]; then
        echo "parity: SKIPPED, $WASM not built (run 'bash web/build-wasm.sh', needs Docker)"
        exit 77
    fi
    echo "parity: $WASM not found: run 'bash web/build-wasm.sh' first" >&2
    exit 1
fi
for f in "$RENDER" "$COMPARE"; do
    [[ -x "$f" ]] || { echo "parity: $f not built: cmake --build $BUILD" >&2; exit 1; }
done

mkdir -p "$BUILD"
WORK="$(mktemp -d "$BUILD/parity.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT

PRESETS=("$PROJECT/presets/init.json")
if [[ -d "$PROJECT/presets/factory" ]]; then
    while IFS= read -r p; do PRESETS+=("$p"); done < <(find "$PROJECT/presets/factory" -name '*.json' | LC_ALL=C sort)
fi

# variant = "<label>|<rate>|<extra args...>"
VARIANTS=("base|48000|")
if [[ $QUICK -eq 0 ]]; then
    VARIANTS+=("age1|48000|--set age=1"
               "age1-print-dropouts|48000|--set age=1 --set tape_print=1 --set tape_dropouts=1"
               "base-44100|44100|"
               "base-96000|96000|"
               "lfo-pulse|48000|--set mod1_src=lfo1 --set mod1_dst=cutoff --set mod1_amount=0.6 --set mod2_src=lfo2 --set mod2_dst=pitch --set mod2_amount=0.05 --set lfo2_shape=sine --set lfo2_rate=5 --set lfo1_mode=per_voice --set pulse_on=1 --set pulse_rate=1/16 --set pulse_pattern=23205 --set pulse_swing=0.3 --set pulse_cutoff=0.5"
               "fx-pingpong-shimmer|48000|--set echo_type=pingpong --set echo_mix=0.5 --set echo_feedback=0.7 --set echo_sync=1/8 --set reverb_shimmer=1 --set reverb_mix=0.6 --set chorus_mode=I+II --set chorus_noise=1"
               "fx-analog-selfosc|48000|--set echo_type=analog --set echo_feedback=1.1 --set echo_mix=0.5 --set reverb_decay=60 --set reverb_mix=0.5 --set echo_wow=1"
               "fx-tape-heads-96k|96000|--set echo_heads=3 --set echo_feedback=0.8 --set echo_mix=0.6 --set echo_spread=1 --set reverb_size=1 --set reverb_mod=1 --set age=1 --set dream=0.8"
               "tracking-drift|48000|--set tracking=0.6 --set tracking_drift=1 --set age=1"
               "lfo-wow-stereo|48000|--set mod1_src=lfo1 --set mod1_dst=pan --set mod1_amount=0.7 --set lfo1_stereo=120 --set lfo1_shape=smooth_random --set lfo1_rate=3 --set mod2_src=lfo2 --set mod2_dst=wow --set mod2_amount=0.5 --set age=1")
fi

pass=0
fail=0
printf '%-14s %-26s %-22s %12s %12s  %s\n' MIDI PRESET VARIANT PEAK_dBFS RMS_dBFS RESULT
for preset in "${PRESETS[@]}"; do
    pname="$(basename "$preset" .json)"
    for midi in "$PROJECT"/test-midi/*.mid; do
        mname="$(basename "$midi" .mid)"
        for v in "${VARIANTS[@]}"; do
            IFS='|' read -r label rate extra <<<"$v"
            # shellcheck disable=SC2086
            if ! "$RENDER" --preset "$preset" --midi "$midi" --out "$WORK/native.wav" --seed 0 --rate "$rate" --block 512 $extra 2>"$WORK/native.err"; then
                echo "FAIL $mname/$pname/$label: native render failed: $(cat "$WORK/native.err")"; fail=$((fail + 1)); continue
            fi
            # shellcheck disable=SC2086
            if ! node "$NODE_RENDER" --preset "$preset" --midi "$midi" --out "$WORK/wasm.wav" --seed 0 --rate "$rate" --block 128 $extra 2>"$WORK/wasm.err"; then
                echo "FAIL $mname/$pname/$label: wasm render failed: $(cat "$WORK/wasm.err")"; fail=$((fail + 1)); continue
            fi
            out="$("$COMPARE" "$WORK/native.wav" "$WORK/wasm.wav")"
            rc=$?
            peak="$(awk '/peak_diff_dbfs/ {print $2}' <<<"$out")"
            rms="$(awk '/rms_diff_dbfs/ {print $2}' <<<"$out")"
            if [[ $rc -eq 0 ]]; then
                res=ok; pass=$((pass + 1))
            else
                res="FAIL: $out"; fail=$((fail + 1))
            fi
            printf '%-14s %-26s %-22s %12s %12s  %s\n' "$mname" "$pname" "$label" "${peak:-?}" "${rms:-?}" "$res"
        done
    done
done
echo "parity: $pass passed, $fail failed"
[[ $fail -eq 0 ]]
