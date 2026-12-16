#!/usr/bin/env bash
# AU <-> native parity: renders every test-midi/*.mid (top level, as tools/parity.sh does) x (presets/init.json +
# presets/factory/{polyphonic,monophonic}/<category>/*.json) once with tapedream-render (the native engine) and once with tapedream-plugin-render (the
# real plug-in Processor: state load, parameters, MIDI conversion, transport), both at seed 0, block 512, 48 kHz, then
# runs tapedream-compare (peak < -80 dBFS, RMS < -100 dBFS: the same thresholds as the WASM parity; never loosen them).
# Prints how many pairs are also byte-identical. Exits non-zero on any failure.
#
# Usage: parity.sh NATIVE_RENDER COMPARE PLUGIN_RENDER [--quick] [--jobs=N]
#   --quick   representative subset: init + the first monophonic and the first polyphonic factory preset x chord_pad, melody, tape_stop, freeze
#   --jobs=N  pairs run N at a time (default 4: the M1 has 8 cores); the report order is fixed (MIDI file, then preset)
set -uo pipefail

PROJECT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
RENDER="${1:?path to tapedream-render}"
COMPARE="${2:?path to tapedream-compare}"
PLUGIN="${3:?path to tapedream-plugin-render}"
QUICK=0
JOBS=4
shift 3
for arg in "$@"; do
    case "$arg" in
        --quick) QUICK=1 ;;
        --jobs=*) JOBS="${arg#--jobs=}" ;;
        *) echo "parity: unknown argument '$arg'" >&2; exit 2 ;;
    esac
done
[[ "$JOBS" =~ ^[0-9]+$ ]] || { echo "parity: --jobs needs a whole number" >&2; exit 2; }
(( JOBS < 1 )) && JOBS=1
(( JOBS > 16 )) && JOBS=16
for f in "$RENDER" "$COMPARE" "$PLUGIN"; do
    [[ -x "$f" ]] || { echo "parity: $f is not built" >&2; exit 1; }
done

WORK="$(mktemp -d "${TMPDIR:-/tmp}/tapedream-parity.XXXXXX")"
trap 'rm -rf "$WORK"' EXIT
RES="$WORK/res"
mkdir -p "$RES"

PRESETS=("$PROJECT/presets/init.json")
while IFS= read -r p; do PRESETS+=("$p"); done < <(find "$PROJECT/presets/factory" -name '*.json' | LC_ALL=C sort)
MIDIS=()
while IFS= read -r m; do MIDIS+=("$m"); done < <(find "$PROJECT/test-midi" -maxdepth 1 -name '*.mid' | LC_ALL=C sort)
if [[ $QUICK -eq 1 ]]; then
    first_mono="$(printf '%s\n' "${PRESETS[@]}" | grep -m1 '/factory/monophonic/' || true)"
    first_poly="$(printf '%s\n' "${PRESETS[@]}" | grep -m1 '/factory/polyphonic/' || true)"
    PRESETS=("${PRESETS[0]}")
    [[ -n "$first_mono" ]] && PRESETS+=("$first_mono")
    [[ -n "$first_poly" ]] && PRESETS+=("$first_poly")
    MIDIS=()
    for n in chord_pad melody tape_stop freeze; do MIDIS+=("$PROJECT/test-midi/$n.mid"); done
fi

# One pair: run_case <seq> <midi> <preset>. Works in its own directory; leaves the result line in $RES/<seq>.out and 0 (ok,
# not identical), 2 (ok, byte-identical) or 1 (failed) in $RES/<seq>.rc, so pairs can run concurrently and be reported in order.
run_case() {
    local seq="$1" midi preset
    IFS=$'\t' read -r _ midi preset < <(sed -n "$((10#$seq + 1))p" "$CASES")
    local mname pname dir out rc peak rms res
    mname="$(basename "$midi" .mid)"; pname="$(basename "$preset" .json)"
    dir="$WORK/c$seq"; mkdir -p "$dir"
    printf '1' > "$RES/$seq.rc"
    if ! "$RENDER" --preset "$preset" --midi "$midi" --out "$dir/native.wav" --seed 0 --rate 48000 --block 512 2>"$dir/native.err"; then
        echo "FAIL $mname/$pname: native render failed: $(cat "$dir/native.err")" > "$RES/$seq.out"; rm -rf "$dir"; return 0
    fi
    if ! "$PLUGIN" --preset "$preset" --midi "$midi" --out "$dir/plugin.wav" --seed 0 --rate 48000 --block 512 2>"$dir/plugin.err"; then
        echo "FAIL $mname/$pname: plugin render failed: $(cat "$dir/plugin.err")" > "$RES/$seq.out"; rm -rf "$dir"; return 0
    fi
    out="$("$COMPARE" "$dir/native.wav" "$dir/plugin.wav")"
    rc=$?
    peak="$(awk '/peak_diff_dbfs/ {print $2}' <<<"$out")"
    rms="$(awk '/rms_diff_dbfs/ {print $2}' <<<"$out")"
    if [[ $rc -eq 0 ]]; then
        res=ok
        if cmp -s "$dir/native.wav" "$dir/plugin.wav"; then printf '2' > "$RES/$seq.rc"; else printf '0' > "$RES/$seq.rc"; fi
    else
        res="FAIL: $out"
    fi
    printf '%-14s %-24s %12s %12s  %s\n' "$mname" "$pname" "${peak:-?}" "${rms:-?}" "$res" > "$RES/$seq.out"
    rm -rf "$dir"
}
export -f run_case
export RENDER COMPARE PLUGIN WORK RES CASES

CASES="$WORK/cases"
: > "$CASES"
seq=0
for midi in "${MIDIS[@]}"; do
    for preset in "${PRESETS[@]}"; do
        printf '%06d\t%s\t%s\n' "$seq" "$midi" "$preset" >> "$CASES"
        seq=$((seq + 1))
    done
done
[[ $seq -gt 0 ]] && seq -f '%06g' 0 $((seq - 1)) | xargs -n1 -P "$JOBS" bash -c 'run_case "$1"' _

pass=0
fail=0
exact=0
printf '%-14s %-24s %12s %12s  %s\n' MIDI PRESET PEAK_dBFS RMS_dBFS RESULT
for rcf in "$RES"/*.rc; do
    [[ -e "$rcf" ]] || continue
    base="${rcf%.rc}"
    case "$(cat "$rcf")" in
        0) pass=$((pass + 1)) ;;
        2) pass=$((pass + 1)); exact=$((exact + 1)) ;;
        *) fail=$((fail + 1)) ;;
    esac
    if [[ -f "$base.out" ]]; then cat "$base.out"; else echo "FAIL case $(basename "$base"): the worker produced no result"; fi
done
if [[ $((pass + fail)) -ne $seq ]]; then
    echo "parity: only $((pass + fail)) of $seq cases ran" >&2
    fail=$((fail + seq - pass - fail))
fi
echo "parity: $pass passed ($exact byte-identical), $fail failed"
if [[ $pass -eq 0 ]]; then
    echo "parity: FAILED, nothing was compared (pass count is 0)" >&2
    exit 1
fi
[[ $fail -eq 0 ]]
