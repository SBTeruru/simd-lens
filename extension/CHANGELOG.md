# Changelog

## 0.2.0

Setting up a project no longer needs a clone of the repository.

- `simd-lens-cli` is bundled for Windows x64 and Linux x64 (including WSL and Remote - SSH), and the
  extension runs it when a build writes optimization records, and at startup when the report is older
  than them. **SIMD Lens: Run simd-lens-cli** runs it by hand.
- **SIMD Lens: Enable for This CMake Project** adds the bundled records module to CMake Tools'
  `cmake.configureSettings` without editing the project, and **Disable for This CMake Project** removes it.
- No `-g` is needed. On Windows the records module adds line tables and links a PDB for VTune.
- New settings: `simdLens.autoRun`, `simdLens.buildDirectory`, `simdLens.cliPath`, and
  `simdLens.vtuneCsv`, `simdLens.vtuneLoops`, `simdLens.perfReport`, `simdLens.perfScript` for profiles.
- `simdLens.jsonPath` now defaults to `simd-lens.json` in `simdLens.buildDirectory`.

## 0.1.0

First release.

- Line backgrounds and gutter icons for vectorized, partially vectorized, missed and hot missed loops.
- Hover with the compiler's reasons, the vector width and the CPU time (VTune or `perf`).
- Problems panel entries, a status bar summary and **SIMD Lens: Show Missed Vectorizations**.
- Faded markers when the source changed after the build.
