# Testing

The project has two test suites: a Catch2 suite for the C++ engine, run through
CTest, and a `cargo test` suite for the Rust scene tool. They are independent —
neither builds or invokes the other.

## Running the C++ suite

Prerequisites and preset details are in [building.md](building.md).

```bash
cmake --preset dev
cmake --build --preset dev
ctest --preset dev
```

`cmake --workflow --preset dev` does all three in one step, and
`scripts/run-workflows.sh` does it for every preset in turn (see
[building.md](building.md#presets)).

Cases are registered individually via `catch_discover_tests`, so a crash isolates
to one case rather than taking down the run. Catch2 tags are exposed as CTest
labels, and test names are matchable by regex:

```bash
ctest --preset dev -R Vec3        # by name
ctest --preset dev -L '\[bvh\]'   # by tag
```

Discovery happens at build time: the test binary is executed once during the
build to enumerate cases. A failure at that point surfaces as a build error, not
a test error.

## Running the Rust suite

```bash
cd tools/scene-tool
cargo test --locked
```

## What each build configuration checks

The same suite is run under several configurations, each answering a different
question.

| Preset | What it adds |
|---|---|
| `dev` | Debug, warnings as errors. The everyday build. |
| `asan-ubsan` | AddressSanitizer and UndefinedBehaviorSanitizer, with `-fno-sanitize-recover=all` so the first report fails the run. |
| `tsan` | ThreadSanitizer: data races and lock-order inversions, stopping at the first report. It cannot share a build with `asan-ubsan`. Run locally; CI runs `tsan-stats` instead, which covers everything this build does. |
| `tsan-stats` | ThreadSanitizer with the traversal counters compiled in, the only build in which it sees threads counting and their totals being merged. It also runs every line `tsan` does, so it is the one CI runs. |
| `release` | Optimizer and ThinLTO. Catches issues that only appear once the compiler is allowed to transform the code. |
| `release-stats` | The traversal counters compiled in. The only configuration in which the counted branch of the counter tests runs; everywhere else the counters compile out and those cases check that nothing is counted. CI runs it in the counter regression job. |

Both scalar precisions are worth exercising, since tolerances and a few
numerical paths depend on the width of `Float` (see [building.md](building.md)).
`float` is the default; `dev-double` builds and tests the other:

```bash
cmake --preset dev-double
cmake --build --preset dev-double
ctest --preset dev-double
```

## Layout

`tests/` mirrors the engine's directory structure — `tests/geometry/` holds the
tests for `src/geometry/`, and so on. The include root is `tests/` itself, so
shared headers are addressed by path (`support/test_support.hpp`) rather than by
bare filename.

`tests/support/` holds the helpers shared across suites: comparison utilities
with `Float`-dependent tolerances, an RAII temporary directory, log capture and
silencing, a texture that records the coordinates it was sampled at, and helpers
for asserting on distributions.

`tests/smoke/` is not a unit suite. It is a build-configuration canary: it
asserts that the scalar type, the NaN and infinity semantics, and the linkage of
each layer are what the build was configured to produce.

Fixture paths are baked in as compile definitions (`PT_SCENES_DIR`,
`PT_ASSETS_DIR`) rather than resolved from the working directory, so cases stay
correct under `ctest -j` and inside IDEs.

## Thread invariance

A render must not depend on how many threads produced it, or on how the image
was cut into tiles. Every sample is seeded from its pixel and pass alone, each
pixel is written by one tile per pass, and passes run in order, so every pixel
adds the same samples in the same order whatever the schedule. That is what
makes the result exact rather than close: floating-point addition is not
associative, and a pixel that summed its samples in another order would differ
in its last bits.

`tests/render/thread_invariance_test.cpp` holds that claim against the real
pipeline. Each case loads a shipped scene, renders it serially as the
reference, renders it again on another pool size and tile size, and compares
the two images bit for bit and the traversal counters exactly. Bits, not `==`:
`==` treats `+0` and `-0` as equal and a NaN as unequal to itself.

A small render can be finished by the calling thread before any worker wakes,
and a comparison between two serial renders proves nothing. The test therefore
wraps the integrator in one that holds the first thread to start tracing until
a second one has started too, and fails if that never happens.

The scene is loaded inside each render, after its pool exists, so a stage that
is later handed the pool is covered by the same comparison.

Two other checks cover what this one cannot. `scripts/check-determinism.sh`
asserts the same property from outside, on the shipped binary (see
[golden-images.md](golden-images.md#determinism)). The `tsan-stats` CI leg
checks the mechanism: that no two threads touch the same memory without
synchronisation. The questions differ: a race need not change the output on
any given run, and an atomic sum of floats, race-free by construction, still
depends on the order in which the threads arrive.

## Traversal kernels

The binary carries one set of traversal kernels per instruction set and picks
one when a scene is built. Which one ran must not show in the result: every set
performs the same operations in the same order, only on wider registers.

`tests/geometry/traversal_kernels_test.cpp` compares the sets query by query,
bit for bit, over a world holding every kind of primitive on both levels. The
rays include those with zero components, where a slab test meets a NaN and the
answer depends on how an instruction orders it. On a CPU with only the baseline
set the case is skipped.

`scripts/check-isa.sh` asserts the same from outside, on the shipped binary and
every scene. It then runs that binary on an emulated CPU without AVX. That part
has no counterpart in the suite: a wider instruction that leaked into shared
code runs without complaint on every machine that has it.

The guarantee holds on one machine. Between two CPU generations the C library
may pick another `sin` or `cos`, whose last bit can differ, whatever the
kernels do.

## Progressive sessions

The interactive viewer does not drive the renderer itself. A render session
(`include/pt/render/render_session.hpp`) runs the pass loop on a thread of its
own, takes parameter changes from the frontend and hands it finished images.
It lives in the engine rather than in the viewer so that this suite, and the
`tsan-stats` leg, can hold it to account.

`tests/render/render_session_test.cpp` checks four properties, each from the
frontend's side of the boundary:

- **A converged session shows exactly the offline render**, bit for bit, on one
  thread and on several. A screenshot from the viewer is the image the renderer
  would have written.
- **A session converges to its last update as if the others never happened.**
  Updates arrive faster than passes complete, so most cancel a pass midway;
  nothing from a cancelled pass or an earlier camera may survive the restart.
- **No image taken after an update shows older parameters.** A frontend that
  measures latency by matching images to the change that produced them
  depends on this.
- **A session can be destroyed mid-render.** The target is a million passes
  away, so the case can only fail by hanging.

Cancellation itself is tested a level down: a cancelled pass stops at a tile
boundary, is not counted, and leaves nothing behind once the accumulator is
reset. A session that fails on its own thread reports the exception to the
frontend; that path is not exercised, because the session builds its own
integrator and offers no point to inject a failure.

## Golden images

Rendered output is checked separately, by comparing renders against a tracked
reference set rather than by assertion. That mechanism, including how to
regenerate the references, is documented in
[golden-images.md](golden-images.md).

Reproducibility is checked on its own rather than as a side effect of that
comparison, since the comparison now carries a tolerance;
`scripts/check-determinism.sh` is what asserts it, between runs and between
thread counts.

## Scope

The suite covers the engine library (`include/pt/`, `src/`) and the scene tool.
Two areas are deliberately outside it:

- `src/app/cli.cpp` — argument parsing is delegated to CLI11 and exercised by
  running the binary.
- `src/viewer/` — the interactive frontend needs a window and a GL context. Its
  render loop is not part of it: that is the render session above, which is
  tested.

Line coverage is not measured, and the suite is not written against a coverage
target. Cases were added layer by layer as the code was restructured; several
came from investigating a specific bug, and the assertion that pinned the fix
stayed behind.

## Continuous integration

Every push to `main` runs five independent jobs:

- the C++ suite under `dev`, `dev-double`, `release`, `asan-ubsan` and
  `tsan-stats`, with `release` and `asan-ubsan` also rendering one scene end
  to end;
- the Rust suite, plus `cargo clippy` with warnings denied;
- clang-tidy over the `dev-viewer` compilation database, which is configured
  but not built — the analyser needs the commands and the headers, not an
  artefact. `dev` is not used because the viewer's translation units are absent
  from it and would go unanalysed;
- a regression job that validates every scene file, checks that the renderer
  produces byte-identical images on one thread and on several and with every
  set of traversal kernels, runs it on an emulated CPU without AVX, and
  compares a full render of the golden set against the references, uploading
  the difference images when it fails;
- a performance job that runs the C++ suite in the instrumented `release-stats`
  build, then measures the BVH traversal counters over the benchmark set on
  every core and compares them against a baseline recorded on one thread. It
  gates on counters rather than on time, because a shared runner's wall clock
  depend on the thread count or on the traversal kernels, a pass also confirms
  that they do not. The method and the policy are in
  [benchmarks.md](benchmarks.md).

See [`.github/workflows/ci.yml`](../.github/workflows/ci.yml).
