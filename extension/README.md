# SIMD Lens

Shows in the editor which loops the compiler vectorized, and which hot loops it did not.

SIMD Lens reads `simd-lens.json`, written by `simd-lens-cli` from the compiler's optimization records
(Clang, Intel icx / icpx) and, optionally, a VTune or `perf` profile.

## What you see

- **Green**: the loop was vectorized.
- **Yellow**: the loop was not vectorized.
- **Blue, half-filled circle**: only some instances of the loop were vectorized (for example, one template
  instantiation vectorized and another did not).
- **Red**: a loop that was not (fully) vectorized and takes at least `simdLens.hotspotThresholdPercent` of
  the CPU time. A half-filled red circle marks a hot loop that was partially vectorized. This needs a
  profile.
- **Faded**: the source changed after the build, so the data may be out of date.

Hover over the loop keyword (`for`, `while`, `do`) to see the compiler's reason, the vector width and
the CPU time. The status bar shows the share of loops that vectorized, and of hot loops that did.
**SIMD Lens: Show Missed Vectorizations** lists the entries that were not vectorized, hottest first.

## Setup

1. Build `simd-lens-cli` and compile your project with optimization records. See the
   [repository README](https://github.com/SBTeruru/simd-lens#using-it-on-your-project).
2. Run `simd-lens-cli --workspace <repo> --build-dir <repo>/build --clean-yaml` after each build,
   for example as a CMake custom command that depends on your targets.
3. The extension watches `${workspaceFolder}/build/simd-lens.json` and updates when it changes.

## Settings

| Setting | Default | |
|---|---|---|
| `simdLens.jsonPath` | `${workspaceFolder}/build/simd-lens.json` | Where `simd-lens.json` is. |
| `simdLens.hotspotThresholdPercent` | `5` | CPU share at which a loop counts as hot (red). |
| `simdLens.hideColdWarnings` | `false` | With a profile, hide yellow markers of loops below the threshold. |
| `simdLens.showSlpMissed` | `false` | Show missed straight-line (SLP) vectorizations. Clang reports one for almost every line. |
| `simdLens.problemsSeverity` | `information` | How entries appear in the Problems panel: `information`, `warning` (hot loops only) or `off`. |
| `simdLens.problemsScope` | `hotAndOpenFiles` | Which entries appear in the Problems panel: hot loops of every file plus all entries of open files, `all`, or `hot`. |
| `simdLens.enabled` | `true` | Turn the markers on or off (**SIMD Lens: Toggle Markers**). |
