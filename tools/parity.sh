#!/usr/bin/env bash
# Native <-> WASM parity: renders every test-midi/*.mid x (presets/init.json + presets/factory/{polyphonic,monophonic}/<category>/*.json)
# with tapedream-render (block 512) and web/tools/render-wasm.mjs (block 128), then runs
# tapedream-compare (peak < -80 dBFS, RMS < -100 dBFS). Extra variants cover macro/tape settings and
# other sample rates. Exits non-zero on any failure. A failure is a real non-determinism bug (libm leak,
# FMA contraction, uninitialised state): never loosen the tolerance.
#
# Needs web/public/tapedream.wasm (bash web/build-wasm.sh) and a built tapedream-render/-compare
# (cmake --build build); BUILD_DIR overrides the build directory.
# Usage: tools/parity.sh [--quick] [--jobs=N] [--skip-if-no-wasm]
#   --quick            init preset x 48 kHz only, no variants
#   --jobs=N           render/compare pairs run N at a time (default: half the cores, at most 16); the report order is fixed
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
JOBS=$(( $(nproc 2>/dev/null || echo 2) / 2 ))
for arg in "$@"; do
    case "$arg" in
        --quick) QUICK=1 ;;
        --jobs=*) JOBS="${arg#--jobs=}" ;;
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

[[ "$JOBS" =~ ^[0-9]+$ ]] || { echo "parity: --jobs needs a whole number" >&2; exit 2; }
(( JOBS < 1 )) && JOBS=1
(( JOBS > 16 )) && JOBS=16
mkdir -p "$BUILD"
WORK="$(mktemp -d "$BUILD/parity.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
RES="$WORK/res"
mkdir -p "$RES"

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

# One render/compare pair: run_case <seq> <midi> <preset> <label> <rate> <extra args>. Everything it needs is exported; it
# works in its own directory and leaves its result line in $RES/<seq>.out and 0 (ok) or 1 (failed) in $RES/<seq>.rc, so
# the pairs can run concurrently and be reported in a fixed order afterwards.
run_case() {
    local seq="$1" midi preset label rate extra
    IFS=$'\t' read -r _ midi preset label rate extra < <(sed -n "$((10#$seq + 1))p" "$CASES")
    local mname pname dir out rc peak rms res
    mname="$(basename "$midi" .mid)"; pname="$(basename "$preset" .json)"
    dir="$WORK/c$seq"; mkdir -p "$dir"
    printf '1' > "$RES/$seq.rc"   # a worker that dies before finishing counts as a failure
    # shellcheck disable=SC2086
    if ! "$RENDER" --preset "$preset" --midi "$midi" --out "$dir/native.wav" --seed 0 --rate "$rate" --block 512 $extra 2>"$dir/native.err"; then
        echo "FAIL $mname/$pname/$label: native render failed: $(cat "$dir/native.err")" > "$RES/$seq.out"; rm -rf "$dir"; return 0
    fi
    # shellcheck disable=SC2086
    if ! node "$NODE_RENDER" --preset "$preset" --midi "$midi" --out "$dir/wasm.wav" --seed 0 --rate "$rate" --block 128 $extra 2>"$dir/wasm.err"; then
        echo "FAIL $mname/$pname/$label: wasm render failed: $(cat "$dir/wasm.err")" > "$RES/$seq.out"; rm -rf "$dir"; return 0
    fi
    out="$("$COMPARE" "$dir/native.wav" "$dir/wasm.wav")"
    rc=$?
    peak="$(awk '/peak_diff_dbfs/ {print $2}' <<<"$out")"
    rms="$(awk '/rms_diff_dbfs/ {print $2}' <<<"$out")"
    if [[ $rc -eq 0 ]]; then res=ok; printf '0' > "$RES/$seq.rc"; else res="FAIL: $out"; fi
    printf '%-14s %-26s %-22s %12s %12s  %s\n' "$mname" "$pname" "$label" "${peak:-?}" "${rms:-?}" "$res" > "$RES/$seq.out"
    rm -rf "$dir"
}
export -f run_case
export RENDER COMPARE NODE_RENDER WORK RES CASES

# The cases in report order: MIDI file, then preset, then variant (one tab-separated line each; the workers get only the
# number, because BSD xargs refuses long replacement strings).
CASES="$WORK/cases"
: > "$CASES"
seq=0
for midi in "$PROJECT"/test-midi/*.mid; do
    for preset in "${PRESETS[@]}"; do
        for v in "${VARIANTS[@]}"; do
            IFS='|' read -r label rate extra <<<"$v"
            printf '%06d\t%s\t%s\t%s\t%s\t%s\n' "$seq" "$midi" "$preset" "$label" "$rate" "$extra" >> "$CASES"
            seq=$((seq + 1))
        done
    done
done
[[ $seq -gt 0 ]] && seq -f '%06g' 0 $((seq - 1)) | xargs -n1 -P "$JOBS" bash -c 'run_case "$1"' _

pass=0
fail=0
printf '%-14s %-26s %-22s %12s %12s  %s\n' MIDI PRESET VARIANT PEAK_dBFS RMS_dBFS RESULT
for rcf in "$RES"/*.rc; do
    [[ -e "$rcf" ]] || continue
    base="${rcf%.rc}"
    if [[ "$(cat "$rcf")" == "0" ]]; then pass=$((pass + 1)); else fail=$((fail + 1)); fi
    if [[ -f "$base.out" ]]; then cat "$base.out"; else echo "FAIL case $(basename "$base"): the worker produced no result"; fi
done
# A case that never started (xargs stopped early) is a failure too.
if [[ $((pass + fail)) -ne $seq ]]; then
    echo "parity: only $((pass + fail)) of $seq cases ran" >&2
    fail=$((fail + seq - pass - fail))
fi
echo "parity: $pass passed, $fail failed"
# A run that compared nothing (no test-midi files, no presets) must not pass.
if [[ $pass -eq 0 ]]; then
    echo "parity: FAILED, nothing was compared (pass count is 0)" >&2
    exit 1
fi
[[ $fail -eq 0 ]]
