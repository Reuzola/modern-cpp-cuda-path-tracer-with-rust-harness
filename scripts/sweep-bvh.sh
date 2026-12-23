#!/usr/bin/env bash
#
# Measures BVH build settings against each other on the benchmark workload.
#
# A configuration is the default binary run with different renderer arguments,
# so code layout is identical across them and a difference can only come from
# the trees they build. A configuration file names one per line, followed by
# the arguments it passes; the first is the reference the others are reported
# against. Arguments are split on whitespace, and '#' starts a comment line:
#
#     # name   renderer arguments
#     current
#     leaf8    --bvh-max-leaf 8
#
# What an argument cannot select - a compile-time choice such as the tree's
# width - is measured from a build of its own: a leading @<build-dir> runs that
# directory's pathtracer instead, which in --counters mode must be an
# instrumented build. The rounds still interleave every configuration, so drift
# falls on every binary alike; but their code layouts differ, so a cycle
# difference within that layout noise is not a finding.
#
#     w2       @build/release-w2
#     w4       @build/release-w4    --bvh-instance-cost 2
#
# By default each run counts user-space cycles and instructions per sample
# through scripts/count-events.sh, which subtracts loading and tree building.
# Rounds are interleaved, every configuration once per round, so drift over the
# sweep falls on all of them alike; the figure kept is the lowest cycle count
# over the rounds, since a slow run means interference, never a faster tree.
# Pin the whole sweep to one core (taskset -c N): every run inherits it.
#
# --counters runs the instrumented build instead, once per scene and
# configuration: traversal counts per ray, tree size, build time and the
# world tree's SAH cost. Deterministic, so one run and no pinning.
#
# Scenes default to the whole benchmark manifest. Paths are relative to the
# repository root. The output directory is the sweep's own: its previous
# results are replaced. It ends up holding every raw file and summary.tsv,
# which is also printed.
#
# Usage: scripts/sweep-bvh.sh [--counters] [--rounds N] [--threads N] [--out <dir>] <configs> [scene-name ...]
#        --rounds (default 3) applies to cycles only, --threads to counters only

set -euo pipefail
shopt -s inherit_errexit

script_dir=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
repo_root=$(cd -- "${script_dir}/.." && pwd)
cd "${repo_root}"

manifest="benchmarks/manifest.txt"

counters=false
rounds=3
threads=""
out_dir="out/sweep"
configs_file=""
requested=()

while [[ $# -gt 0 ]]; do
    case "$1" in
    --counters)
        counters=true
        shift
        ;;
    --rounds)
        [[ $# -ge 2 ]] || { echo "error: --rounds needs a value" >&2; exit 1; }
        rounds="$2"
        shift 2
        ;;
    --threads)
        # Taken verbatim: the renderer owns the rules for this value.
        [[ $# -ge 2 ]] || { echo "error: --threads needs a value" >&2; exit 1; }
        threads="$2"
        shift 2
        ;;
    --out)
        [[ $# -ge 2 ]] || { echo "error: --out needs a directory" >&2; exit 1; }
        out_dir="$2"
        shift 2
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
        # The first positional is the configuration file, the rest are scenes.
        if [[ -z "${configs_file}" ]]; then
            configs_file="$1"
        else
            requested+=("$1")
        fi
        shift
        ;;
    esac
done

if [[ ! "${rounds}" =~ ^[1-9][0-9]*$ ]]; then
    echo "error: --rounds must be a positive integer, got '${rounds}'" >&2
    exit 1
fi
if [[ -z "${configs_file}" ]]; then
    echo "error: no configuration file given" >&2
    exit 1
fi
if [[ ! -r "${configs_file}" ]]; then
    echo "error: cannot read '${configs_file}'" >&2
    exit 1
fi

names=()
config_args=()
binaries=() # Empty where a configuration runs the default binary
declare -A seen_config=()
while read -r name rest; do
    if [[ -z "${name}" || "${name}" == \#* ]]; then continue; fi

    # Names become file names and awk keys: nothing in them may need quoting.
    if [[ ! "${name}" =~ ^[A-Za-z0-9_.]+$ ]]; then
        echo "error: configuration name '${name}' may hold letters, digits, '_' and '.' only" >&2
        exit 1
    fi
    if [[ -n "${seen_config[${name}]:-}" ]]; then
        echo "error: configuration '${name}' is listed twice" >&2
        exit 1
    fi

    seen_config["${name}"]=1

    binary=""
    if [[ "${rest}" == @* ]]; then
        read -r build_dir rest <<< "${rest}"
        binary="${build_dir#@}/pathtracer"
    fi

    names+=("${name}")
    config_args+=("${rest}")
    binaries+=("${binary}")
done < "${configs_file}"

if [[ ${#names[@]} -eq 0 ]]; then
    echo "error: '${configs_file}' names no configuration" >&2
    exit 1
fi

# Checked before anything runs, like the scene names: a missing build should not cost half a sweep.
for i in "${!names[@]}"; do
    if [[ -n "${binaries[i]}" && ! -x "${binaries[i]}" ]]; then
        echo "error: configuration '${names[i]}' runs '${binaries[i]}', which is not an executable" >&2
        exit 1
    fi
done

# The workload of each scene, from the manifest the other measurements use.
declare -A rows=()
listed=()
while read -r scene width height spp; do
    if [[ -z "${scene}" || "${scene}" == \#* ]]; then continue; fi
    scene_name=$(basename "${scene}" .json)
    rows["${scene_name}"]="${scene} ${width} ${height} ${spp}"
    listed+=("${scene_name}")
done < "${manifest}"

# Checked before anything runs: a typo should not cost a full sweep.
scenes=()
if [[ ${#requested[@]} -eq 0 ]]; then
    scenes=("${listed[@]}")
else
    for scene_name in "${requested[@]}"; do
        if [[ -z "${rows[${scene_name}]:-}" ]]; then
            echo "error: '${scene_name}' is not in ${manifest}" >&2
            exit 1
        fi
        scenes+=("${scene_name}")
    done
fi

# Only the sweep's own results are removed, never the directory: --out may name one that holds other files.
mkdir -p "${out_dir}"
rm -rf "${out_dir}"/round-* "${out_dir}/counters"
rm -f "${out_dir}/summary.tsv"

if [[ "${counters}" == false ]]; then
    # One build up front: nothing may rebuild between configurations, or they would not share a binary.
    if [[ -z "${PATHTRACER:-}" ]]; then
        cmake --build --preset release --target pathtracer >&2
    fi

    for round in $(seq 1 "${rounds}"); do
        mkdir -p "${out_dir}/round-${round}"
        for i in "${!names[@]}"; do
            read -r -a extra <<< "${config_args[i]}"
            echo "==> round ${round}/${rounds}: ${names[i]}" >&2

            # The table is read back from the file; on stdout it would only repeat itself.
            PATHTRACER="${binaries[i]:-${PATHTRACER:-build/release/pathtracer}}" scripts/count-events.sh --no-build --events cycles:u,instructions:u \
                --output "${out_dir}/round-${round}/${names[i]}.tsv" "${scenes[@]}" -- "${extra[@]}" > /dev/null
        done
    done

    # Per scene and configuration: the lowest cycles per sample over the rounds, and the change in
    # cycles and instructions against the first configuration. Instructions are the same in every round.
    awk -F'\t' -v configs="${names[*]}" -v scenes="${scenes[*]}" '
        FNR == 1 { config = FILENAME; sub(/.*\//, "", config); sub(/\.tsv$/, "", config) }
        /^#/ { next }
        {
            k = $1 SUBSEP config
            if (!(k in cycles) || $3 + 0 < cycles[k]) cycles[k] = $3 + 0
            instructions[k] = $5 + 0
        }
        END {
            nc = split(configs, c, " ")
            ns = split(scenes, s, " ")
            printf "scene"
            for (j = 1; j <= nc; j++) printf "\t%s cyc/sample\tcyc %%\tins %%", c[j]
            print ""
            for (i = 1; i <= ns; i++) {
                printf "%s", s[i]
                for (j = 1; j <= nc; j++) {
                    rc = cycles[s[i], c[j]] / cycles[s[i], c[1]]
                    ri = instructions[s[i], c[j]] / instructions[s[i], c[1]]
                    log_cycles[j] += log(rc)
                    log_instructions[j] += log(ri)
                    printf "\t%.1f\t%+.2f\t%+.2f", cycles[s[i], c[j]], 100 * (rc - 1), 100 * (ri - 1)
                }
                print ""
            }
            printf "geomean"
            for (j = 1; j <= nc; j++) printf "\t-\t%+.2f\t%+.2f", 100 * (exp(log_cycles[j] / ns) - 1), 100 * (exp(log_instructions[j] / ns) - 1)
            print ""
        }' "${out_dir}"/round-*/*.tsv | tee "${out_dir}/summary.tsv"
else
    stats_renderer="${PATHTRACER_STATS:-build/release-stats/pathtracer}"
    if [[ -z "${PATHTRACER_STATS:-}" ]]; then
        cmake --build --preset release-stats --target pathtracer >&2
    fi
    if [[ ! -x "${stats_renderer}" ]]; then
        echo "error: renderer not found at '${stats_renderer}'" >&2
        echo "hint:  cmake --preset release-stats && cmake --build --preset release-stats" >&2
        exit 1
    fi

    # Empty leaves the renderer on its default; the counters do not depend on it.
    thread_args=()
    if [[ -n "${threads}" ]]; then
        thread_args=(--threads "${threads}")
    fi

    mkdir -p "${out_dir}/counters"
    rows_file="${out_dir}/counters/rows.tsv"
    : > "${rows_file}"

    for i in "${!names[@]}"; do
        read -r -a extra <<< "${config_args[i]}"
        records="${out_dir}/counters/${names[i]}.ndjson"
        : > "${records}"

        for scene_name in "${scenes[@]}"; do
            read -r scene width height spp <<< "${rows[${scene_name}]}"
            echo "==> ${names[i]}: ${scene_name}" >&2
            "${binaries[i]:-${stats_renderer}}" "${scene}" --width "${width}" --height "${height}" --spp "${spp}" \
                --log-level warning "${thread_args[@]}" --bench --bench-runs 1 "${extra[@]}" < /dev/null >> "${records}"
        done

        jq -r --arg config "${names[i]}" '
            [(.scene | split("/") | last | rtrimstr(".json")), $config,
             (.traversal.node_tests / .traversal.ray_queries), (.traversal.leaf_tests / .traversal.ray_queries),
             (.traversal.instance_entries / .traversal.ray_queries),
             (.traversal.node_visits / .traversal.ray_queries),
             .bvh.nodes, .bvh.leaves, .bvh.build_ms, .bvh.sah_cost] | @tsv' "${records}" >> "${rows_file}"
    done

    # One line per scene and configuration, grouped by scene, with every test per ray and every step per ray
    # against the first configuration. A step is not a test: a wider node takes fewer steps and tests more boxes
    # in each, so the two are reported apart. SAH cost compares only between configurations that price alike.
    # A reference tree that is a single leaf takes no step at all, and no change can be stated against it.
    awk -F'\t' -v configs="${names[*]}" -v scenes="${scenes[*]}" '
        function change(now, ref) { return ref > 0 ? sprintf("%+.2f", 100 * (now / ref - 1)) : "-" }
        { for (f = 3; f <= 10; f++) value[$1, $2, f] = $f }
        END {
            nc = split(configs, c, " ")
            ns = split(scenes, s, " ")
            print "scene\tconfig\tnode/ray\tleaf/ray\tinst/ray\ttests/ray\ttests %\tvisits/ray\tvisits %\tnodes\tleaves\tbuild ms\tSAH cost"
            for (i = 1; i <= ns; i++) {
                ref = value[s[i], c[1], 3] + value[s[i], c[1], 4] + value[s[i], c[1], 5]
                ref_visits = value[s[i], c[1], 6]
                for (j = 1; j <= nc; j++) {
                    tests = value[s[i], c[j], 3] + value[s[i], c[j], 4] + value[s[i], c[j], 5]
                    visits = value[s[i], c[j], 6]
                    printf "%s\t%s\t%.2f\t%.3f\t%.3f\t%.2f\t%s\t%.2f\t%s\t%d\t%d\t%.1f\t%.3f\n", s[i], c[j],
                        value[s[i], c[j], 3], value[s[i], c[j], 4], value[s[i], c[j], 5], tests,
                        change(tests, ref), visits, change(visits, ref_visits),
                        value[s[i], c[j], 7], value[s[i], c[j], 8], value[s[i], c[j], 9], value[s[i], c[j], 10]
                }
            }
        }' "${rows_file}" | tee "${out_dir}/summary.tsv"
fi
