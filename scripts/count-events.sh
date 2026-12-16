#!/usr/bin/env bash
#
# Counts the user-space hardware events of a single-threaded render of each
# benchmark scene, optionally against an earlier count.
#
# Instruction-stream events (instructions, retired branches) are identical on
# every run of the same binary, scene and seed. Machine-state events
# (mispredictions, cycles) vary; pin the script (taskset -c N) for those.
#
# Loading and tree building are subtracted: each scene runs at its manifest
# workload and as one sample of one pixel. Only additive counts qualify.
#
# Events share one run, one counter each; a set that would multiplex is
# refused. Use perf event names, comma-separated; raw specs cannot be given.
#
# The workload is benchmarks/manifest.txt, as in benchmark records and profiles.
#
# The release binary is built first; --no-build or PATHTRACER skips that.
#
# perf: PERF, else PATH if it runs, else the newest under /usr/lib/linux-tools.
#
# Arguments after -- reach the renderer on both runs of a scene, the one-pixel
# run included: that run is what subtracts loading and tree building, so it has
# to build the same tree.
#
# Output, tab-separated, one line per scene: the name, then each event's render
# count and count per sample. --baseline adds the baseline's count and the
# change in percent per event; "-" if it has none.
#
# Usage: scripts/count-events.sh [--no-build] [--events <list>] [--baseline <file>] [--output <file>] [scene-name ...] [-- renderer-args...]
#        --events defaults to instructions:u

set -euo pipefail

# Makes a failure inside $(...) stop the script.
shopt -s inherit_errexit

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "${script_dir}/.." && pwd)
cd "${repo_root}"

manifest="benchmarks/manifest.txt"

# The timing build; the instrumented one counts itself.
renderer="${PATHTRACER:-build/release/pathtracer}"

events="instructions:u"
baseline=""
output="out/events.tsv"
requested=()
build=true
renderer_args=()

while [[ $# -gt 0 ]]; do
    case "$1" in
    --no-build)
        build=false
        shift
        ;;
    --events)
        [[ $# -ge 2 ]] || { echo "error: --events needs a list" >&2; exit 1; }
        events="$2"
        shift 2
        ;;
    --baseline)
        [[ $# -ge 2 ]] || { echo "error: --baseline needs a file" >&2; exit 1; }
        baseline="$2"
        shift 2
        ;;
    --output)
        [[ $# -ge 2 ]] || { echo "error: --output needs a file" >&2; exit 1; }
        output="$2"
        shift 2
        ;;
    --)
        shift
        renderer_args=("$@")
        break
        ;;
    -h | --help)
        sed -n '2,/^$/s/^# \?//p' "${BASH_SOURCE[0]}"
        exit 0
        ;;
    -*)
        echo "error: unknown option '$1'" >&2
        exit 1
        ;;
    *)
        requested+=("$1")
        shift
        ;;
    esac
done

# perf gets the list whole; the report walks it per event.
IFS=, read -r -a event_list <<< "${events}"
if [[ ${#event_list[@]} -eq 0 ]]; then
    echo "error: --events names no event" >&2
    exit 1
fi
for event in "${event_list[@]}"; do
    if [[ -z "${event}" ]]; then
        echo "error: --events holds an empty name: '${events}'" >&2
        exit 1
    fi
done

# A stale binary would hide the change being measured.
if [[ "${build}" == true && -z "${PATHTRACER:-}" ]]; then
    cmake --build --preset release --target pathtracer >&2
fi

if [[ ! -x "${renderer}" ]]; then
    echo "error: renderer not found at '${renderer}'" >&2
    echo "hint:  cmake --preset release && cmake --build --preset release" >&2
    exit 1
fi

if [[ -n "${PERF:-}" ]]; then
    perf="${PERF}"
elif perf --version > /dev/null 2>&1; then
    perf="perf"
else
    perf=$(printf '%s\n' /usr/lib/linux-tools/*/perf | sort -V | tail -n 1)
fi

if ! "${perf}" --version > /dev/null 2>&1; then
    echo "error: no working perf found; set PERF to its path" >&2
    exit 1
fi

if [[ -n "${baseline}" && ! -r "${baseline}" ]]; then
    echo "error: cannot read baseline '${baseline}'" >&2
    exit 1
fi

# Check names first: a typo should not cost a full pass.
declare -A listed=()
while read -r scene _; do
    if [[ -z "${scene}" || "${scene}" == \#* ]]; then continue; fi
    listed["$(basename "${scene}" .json)"]=1
done < "${manifest}"

declare -A wanted=()
for name in "${requested[@]}"; do
    if [[ -z "${listed[${name}]:-}" ]]; then
        echo "error: '${name}' is not in ${manifest}" >&2
        exit 1
    fi
    wanted["${name}"]=1
done

perf_out=$(mktemp)
perf_log=$(mktemp)
trap 'rm -f "${perf_out}" "${perf_log}"' EXIT

# Counts of one run, space-separated in --events order. stdin is closed so
# nothing eats the manifest.
count_events() {
    if ! "${perf}" stat -x, -e "${events}" -o "${perf_out}" -- \
        "${renderer}" "$@" --threads 1 --bench --bench-runs 1 --log-level warning < /dev/null > /dev/null 2> "${perf_log}"; then
        echo "error: the counted run failed:" >&2
        cat "${perf_log}" >&2
        exit 1
    fi

    # Per event: count, unit, name, time, percent counted. Below 100 percent
    # is multiplexed; a line count mismatch means a hybrid CPU.
    if ! awk -F, -v expected="${#event_list[@]}" '
        /^#/ || NF < 5 { next }
        {
            ++seen
            if ($1 !~ /^[0-9]+$/) {
                printf "error: %s was not counted: %s\n", $3, $1 > "/dev/stderr"
                failed = 1
            } else if ($5 + 0 < 100) {
                printf "error: %s was multiplexed: counted for %s%% of the run\n", $3, $5 > "/dev/stderr"
                failed = 1
            }
            counts = counts (seen > 1 ? " " : "") $1
        }
        END {
            if (!failed && seen != expected) {
                printf "error: perf reported %d lines for %d events\n", seen, expected > "/dev/stderr"
                failed = 1
            }
            if (failed) exit 1
            print counts
        }' "${perf_out}"; then
        echo "perf output was:" >&2
        cat "${perf_out}" >&2
        exit 1
    fi
}

# Baseline count for a scene and event, by header name; empty if missing.
baseline_count() {
    awk -F'\t' -v scene="$1" -v event="$2" '
        NR == 1 { for (i = 2; i <= NF; i++) if ($i == event) column = i; next }
        column && $1 == scene { print $column; exit }' "${baseline}"
}

mkdir -p "$(dirname -- "${output}")"

header="# scene"
for event in "${event_list[@]}"; do
    header+="\t${event}\t${event}/sample"
    if [[ -n "${baseline}" ]]; then
        header+="\t${event} baseline\t${event} change%"
    fi
done
printf '%b\n' "${header}" | tee "${output}"

# Manifest on fd 3 keeps the loop's stdin free.
while read -r scene width height spp <&3; do
    if [[ -z "${scene}" || "${scene}" == \#* ]]; then continue; fi

    name=$(basename "${scene}" .json)
    if [[ ${#wanted[@]} -gt 0 && -z "${wanted[${name}]:-}" ]]; then continue; fi

    echo "==> ${name}" >&2

    # Separate assignments, so a failed count stops the script.
    full_line=$(count_events "${scene}" --width "${width}" --height "${height}" --spp "${spp}" "${renderer_args[@]}")
    setup_line=$(count_events "${scene}" --width 1 --height 1 --spp 1 "${renderer_args[@]}")
    read -r -a full <<< "${full_line}"
    read -r -a setup <<< "${setup_line}"

    samples=$((width * height * spp))
    line="${name}"

    for i in "${!event_list[@]}"; do
        render=$((full[i] - setup[i]))
        per_sample=$(awk -v r="${render}" -v n="${samples}" 'BEGIN { printf "%.3f", r / n }')
        line+="\t${render}\t${per_sample}"

        if [[ -n "${baseline}" ]]; then
            before=$(baseline_count "${name}" "${event_list[i]}")

            # No percentage from a zero baseline.
            if [[ "${before}" =~ ^-?[0-9]+$ && "${before}" != 0 ]]; then
                change=$(awk -v a="${render}" -v b="${before}" 'BEGIN { printf "%+.3f", 100 * (a - b) / b }')
                line+="\t${before}\t${change}"
            else
                line+="\t-\t-"
            fi
        fi
    done

    printf '%b\n' "${line}" | tee -a "${output}"
done 3< "${manifest}"
