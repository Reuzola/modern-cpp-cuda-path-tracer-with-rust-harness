#!/usr/bin/env bash
# Runs every CMake workflow preset, or only those named, and prints a pass/fail
# table at the end. A failure does not stop the run.
# Each step gets one line on the terminal; the full output goes to
# out/workflows/<preset>.log, which is kept only if the workflow fails.
# --jobs N runs up to N tests at once (default 1); only the test step uses it.
# Exit status: 0 all passed, 1 some failed, 2 could not run, 130 interrupted.
#
# Usage: scripts/run-workflows.sh [--jobs N] [preset ...]

set -euo pipefail

# `cmake --workflow` reads the presets from the working directory.
script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "${script_dir}/.." && pwd)
cd "${repo_root}"

log_dir="out/workflows"

jobs=1
selected=()

while [[ $# -gt 0 ]]; do
    case "$1" in
    -h | --help)
        sed -n '2,/^$/s/^# \?//p' "${BASH_SOURCE[0]}"
        exit 0
        ;;
    --jobs)
        if [[ $# -lt 2 ]]; then
            echo "error: --jobs needs a number" >&2
            exit 2
        fi
        jobs=$2
        shift 2
        ;;
    --jobs=*)
        jobs=${1#--jobs=}
        shift
        ;;
    -*)
        echo "error: unknown option '$1'" >&2
        exit 2
        ;;
    *)
        selected+=("$1")
        shift
        ;;
    esac
done

if [[ ! "${jobs}" =~ ^[1-9][0-9]*$ ]]; then
    echo "error: --jobs takes a positive whole number, not '${jobs}'" >&2
    exit 2
fi

# The workflow starts ctest itself; this variable is the only way in.
export CTEST_PARALLEL_LEVEL="${jobs}"

if ! command -v cmake >/dev/null 2>&1; then
    echo "error: 'cmake' not found on PATH" >&2
    exit 2
fi

# CMake's own error for an unset VCPKG_ROOT does not say so.
if [[ -z "${VCPKG_ROOT:-}" ]]; then
    echo "error: VCPKG_ROOT is not set" >&2
    echo "hint:  export VCPKG_ROOT=/path/to/vcpkg  (see docs/building.md)" >&2
    exit 2
fi

# CMake's listing resolves includes and user presets and skips hidden ones.
if ! listing=$(cmake --workflow --list-presets 2>&1); then
    echo "error: cmake could not read the workflow presets" >&2
    printf '%s\n' "${listing}" | sed 's/^/    /' >&2
    exit 2
fi

# Lines look like `  "name" - display name`; no match fails loudly below.
available=()
while IFS= read -r line; do
    if [[ "${line}" =~ ^\ +\"([^\"]+)\" ]]; then
        available+=("${BASH_REMATCH[1]}")
    fi
done <<< "${listing}"

if [[ ${#available[@]} -eq 0 ]]; then
    echo "error: cmake listed no workflow presets" >&2
    exit 2
fi

if [[ ${#selected[@]} -eq 0 ]]; then
    selected=("${available[@]}")
else
    declare -A known=()
    declare -A seen=()
    for preset in "${available[@]}"; do
        known["${preset}"]=1
    done

    # Check every name before anything runs; a duplicate counts as a typo.
    invalid=false
    for preset in "${selected[@]}"; do
        if [[ -z "${preset}" || -z "${known[${preset}]:-}" ]]; then
            echo "error: no workflow preset named '${preset}'" >&2
            invalid=true
        elif [[ -n "${seen[${preset}]:-}" ]]; then
            echo "error: workflow preset '${preset}' given twice" >&2
            invalid=true
        else
            seen["${preset}"]=1
        fi
    done

    if [[ "${invalid}" == true ]]; then
        echo "hint:  cmake --workflow --list-presets" >&2
        exit 2
    fi
fi

total=${#selected[@]}

name_width=0
for preset in "${selected[@]}"; do
    if (( ${#preset} > name_width )); then
        name_width=${#preset}
    fi
done

format_duration() {
    local seconds=$1
    if (( seconds >= 3600 )); then
        printf '%dh%02dm%02ds' $((seconds / 3600)) $((seconds % 3600 / 60)) $((seconds % 60))
    else
        printf '%dm%02ds' $((seconds / 60)) $((seconds % 60))
    fi
}

# CMake, Ninja and CTest wording; a mismatch only leaves a line undrawn.
step_pattern='^Executing workflow step [0-9]+ of [0-9]+: ([a-z]+) preset '
build_pattern='^\[ *[0-9]+(/[0-9]+|%)\] '
test_pattern='^ *([0-9]+/[0-9]+) +Test +#[0-9]+: (.*) \.{3,} *(.*)$'

# Redraws the line in place, eliding the middle so it never wraps.
draw_progress() {
    shown=$1

    if [[ "${on_terminal}" == true ]]; then
        local text=$1
        if (( ${#text} > width )); then
            local head=$(( (width - 3) / 2 ))
            local tail=$(( width - 3 - head ))
            text="${text:0:head}...${text:${#text}-tail}"
        fi
        printf '\r%s\033[K' "${text}"
    fi
}

end_progress() {
    if [[ "${on_terminal}" == true ]]; then
        printf '\n'
    else
        printf '%s\n' "${shown}"
    fi
}

# A subshell, so it can ignore Ctrl-C and still finish its line; always exits 0.
show_progress() (
    trap '' INT

    on_terminal=false
    width=0
    shown=""
    step=""

    if [[ -t 1 ]]; then
        on_terminal=true
        read -r _ width < <(stty size 2>/dev/null </dev/tty) || true
        if [[ ! "${width}" =~ ^[0-9]+$ ]]; then
            width=80
        fi
        # One column spare, or some terminals erase the last character.
        width=$((width - 1))
        if (( width < 10 )); then
            width=10
        fi
    fi

    while IFS= read -r line; do
        if [[ "${line}" =~ ${step_pattern} ]]; then
            if [[ -n "${step}" ]]; then
                end_progress
            fi
            step=${BASH_REMATCH[1]}
            draw_progress "==> ${step}"
        elif [[ "${step}" == build && "${line}" =~ ${build_pattern} ]]; then
            draw_progress "==> build ${line}"
        elif [[ "${step}" == test && "${line}" =~ ${test_pattern} ]]; then
            outcome=${BASH_REMATCH[3]}
            while [[ "${outcome}" == *"  "* ]]; do
                outcome=${outcome//  / }
            done
            draw_progress "==> test [${BASH_REMATCH[1]}] ${BASH_REMATCH[2]} ${outcome}"
        fi
    done

    if [[ -n "${step}" ]]; then
        end_progress
    fi

    exit 0
)

# Indices match `selected`; a preset past the end never started.
verdicts=()
durations=()
failed_steps=()

# Ctrl-C reaches cmake directly; this only keeps the script alive for the table.
interrupted=false
trap 'interrupted=true' INT

mkdir -p "${log_dir}"

echo "==> ${total} workflows: ${selected[*]}"

run_start=${SECONDS}
index=0

for preset in "${selected[@]}"; do
    index=$((index + 1))
    log="${log_dir}/${preset}.log"

    echo
    echo "==> [${index}/${total}] ${preset}"

    start=${SECONDS}

    # Into a pipe, Ninja prints a line per compile or link instead of redrawing.
    if cmake --workflow --preset "${preset}" 2>&1 | tee "${log}" | show_progress; then
        code=0
    else
        code=$?
    fi

    durations+=($((SECONDS - start)))

    if [[ "${code}" -eq 0 ]]; then
        verdicts+=("ok")
        failed_steps+=("")
        rm -f "${log}"
    elif [[ "${interrupted}" == true ]]; then
        verdicts+=("STOPPED")
        failed_steps+=("")
    else
        verdicts+=("FAILED")

        # Informational only; the verdict comes from the exit status.
        step=$(sed -n 's/^Executing workflow step [0-9]* of [0-9]*: \([a-z]*\) preset .*/\1/p' "${log}" | tail -n 1)
        failed_steps+=("${step:-?}")
    fi

    if [[ "${interrupted}" == true ]]; then
        break
    fi
done

echo
echo "==> summary"
echo

passed=0
for i in "${!selected[@]}"; do
    preset=${selected[$i]}

    if (( i >= ${#verdicts[@]} )); then
        printf '%-*s  %-7s\n' "${name_width}" "${preset}" "not run"
        continue
    fi

    verdict=${verdicts[$i]}
    duration=$(format_duration "${durations[$i]}")

    case "${verdict}" in
    ok)
        passed=$((passed + 1))
        printf '%-*s  %-7s  %8s\n' "${name_width}" "${preset}" "${verdict}" "${duration}"
        ;;
    FAILED)
        printf '%-*s  %-7s  %8s  %-14s %s\n' "${name_width}" "${preset}" "${verdict}" "${duration}" \
            "at ${failed_steps[$i]}" "${log_dir}/${preset}.log"
        ;;
    *)
        printf '%-*s  %-7s  %8s\n' "${name_width}" "${preset}" "${verdict}" "${duration}"
        ;;
    esac
done

elapsed=$(format_duration $((SECONDS - run_start)))

echo
if [[ "${interrupted}" == true ]]; then
    echo "interrupted: ${passed} of ${total} workflows passed before it, in ${elapsed}"
    exit 130
fi

echo "${passed} of ${total} workflows passed in ${elapsed}"

if [[ "${passed}" -ne "${total}" ]]; then
    exit 1
fi
