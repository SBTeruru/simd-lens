// Copies the files the .vsix ships from the repository: the license and the
// CMake records module (docs/SPECIFICATION.md §6.6).
// Run from extension/ by `npm run package`.
import { copyFileSync, mkdirSync } from 'node:fs';

copyFileSync('../LICENSE', 'LICENSE');
mkdirSync('cmake', { recursive: true });
copyFileSync('../cmake/simd-lens-records.cmake', 'cmake/simd-lens-records.cmake');
