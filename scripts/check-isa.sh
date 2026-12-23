#!/usr/bin/env bash
#
# Checks that the choice of traversal kernels never reaches the image, and that
# the shipped binary still runs on a CPU without the extensions it can use.
#
# 1. Every scene is rendered once per instruction set and the two files are
#    compared byte for byte. EXR, so that no quantisation hides a difference.
# 2. The binary runs on an emulated x86-64 CPU with nothing beyond SSE3. It has
#    to pick the baseline kernels by itself, finish the render, and turn down
#    --isa avx2 with a message. An AVX instruction that leaked out of its own
#    translation unit ends this run with an illegal instruction.
#
# The emulated image is deliberately not compared with the native one: the C
# library picks its own sin and cos by CPU, and the last bit may differ.
#
# --no-emulation drops the second part, for a host without qemu-user.
#
# Usage: scripts/check-isa.sh [--no-emulation]

set -euo pipefail

# Same root resolution as the other scripts: scene paths are relative to the
# repository, not to the caller's working directory.
script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "${script_dir}/.." && pwd)
cd "${repo_root}"

emulation=true

while [[ $# -gt 0 ]]; do
    case "$1" in
    --no-emulation)
        emulation=false
        shift
        ;;
    -h | --help)
        sed -n '2,/^$/s/^# \?//p' "${BASH_SOURCE[0]}"
        exit 0
        ;;
    *)
        echo "error: unexpected argument '$1'" >&2
        exit 1
        ;;
    esac
done

if [[ "$(uname -m)" != x86_64 ]]; then
    echo "error: only x86-64 has a second set of kernels to compare" >&2
    exit 1
fi

# Overridable for out-of-tree builds, matching the other scripts.
renderer="${PATHTRACER:-build/release/pathtracer}"
if [[ ! -x "${renderer}" ]]; then
    echo "error: renderer not found at '${renderer}'" >&2
    echo "hint:  cmake --preset release && cmake --build --preset release" >&2
    exit 1
fi

# Checked before anything is rendered. Skipping quietly would report a pass for
# a question that was never asked.
if [[ "${emulation}" == true ]] && ! command -v qemu-x86_64 > /dev/null; then
    echo "error: qemu-x86_64 not found" >&2
    echo "hint:  sudo apt-get install qemu-user, or pass --no-emulation" >&2
    exit 1
fi

work_dir=$(mktemp -d)
trap 'rm -rf -- "${work_dir}"' EXIT

failures=0

# Small images: a wrong hit shows in any of them, and every scene brings its own
# mix of primitives.
for scene in scenes/*.json; do
    name=$(basename "${scene}" .json)

    for isa in baseline avx2; do
        "${renderer}" "${scene}" --width 96 --height 96 --spp 4 --isa "${isa}" \
            --format exr --output "${work_dir}/${isa}.exr" --log-level warning
    done

    if cmp -s "${work_dir}/baseline.exr" "${work_dir}/avx2.exr"; then
        echo "ok    ${name}"
    else
        echo "FAIL  ${name}: baseline and avx2 render different images" >&2
        failures=$((failures + 1))
    fi
done

if [[ "${emulation}" == true ]]; then
    emulated=(qemu-x86_64 -cpu qemu64 "${renderer}")

    # Between them: quads, instances, and triangles from a loaded mesh.
    for scene in scenes/cornell_box.json scenes/mesh_showcase.json; do
        name=$(basename "${scene}" .json)

        # The status is kept rather than left to set -e, so that the reason is
        # printed next to the scene it belongs to.
        status=0
        "${emulated[@]}" "${scene}" --width 32 --height 32 --spp 1 \
            --output "${work_dir}/emulated.png" --log-level info > "${work_dir}/log" 2>&1 || status=$?

        if [[ "${status}" -ne 0 ]]; then
            cat "${work_dir}/log" >&2
            echo "FAIL  ${name}: exit ${status} on a CPU without AVX (132 is an illegal instruction)" >&2
            failures=$((failures + 1))
        elif ! grep -q "Traversal kernels: baseline" "${work_dir}/log"; then
            echo "FAIL  ${name}: did not pick the baseline kernels on a CPU without AVX" >&2
            failures=$((failures + 1))
        else
            echo "ok    ${name} without AVX"
        fi
    done

    # The message rather than a non-zero status: a crash has one as well.
    refusal=$("${emulated[@]}" scenes/cornell_box.json --isa avx2 \
        --output "${work_dir}/refused.png" 2>&1 || true)
    if [[ "${refusal}" == *"this CPU cannot run avx2"* ]]; then
        echo "ok    --isa avx2 refused without AVX"
    else
        echo "${refusal}" >&2
        echo "FAIL  --isa avx2 was not refused on a CPU without AVX" >&2
        failures=$((failures + 1))
    fi
fi

if [[ "${failures}" -gt 0 ]]; then
    echo "${failures} check(s) failed" >&2
    exit 1
fi
