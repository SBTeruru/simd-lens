// Locating and invoking simd-lens-cli (docs/SPECIFICATION.md §6.5).
// No vscode import.
import * as path from 'path';

export const CLI_NAME = 'simd-lens-cli';

/** Folder under bin/ that holds the bundled binary for a platform, or undefined if none is bundled. */
export function bundledTarget(platform: string, arch: string): string | undefined {
  if (arch !== 'x64') return undefined;
  if (platform === 'win32') return 'win32-x64';
  if (platform === 'linux') return 'linux-x64';
  return undefined;
}

export function exeName(platform: string): string {
  return platform === 'win32' ? `${CLI_NAME}.exe` : CLI_NAME;
}

/** Expands ${workspaceFolder} and resolves a relative path against the folder. Empty stays empty. */
export function expandFolderPath(value: string, folderPath: string): string {
  const expanded = value.trim().replace(/\$\{workspaceFolder\}/g, folderPath);
  if (expanded === '') return '';
  return path.normalize(path.isAbsolute(expanded) ? expanded : path.join(folderPath, expanded));
}

export interface CliRunOptions {
  workspace: string;
  buildDir: string;
  output: string;
  vtuneCsv?: string;
  vtuneLoops?: string;
  perfReport?: string;
  perfScript?: string;
}

/** Arguments for one run; empty profile paths are left out. */
export function cliArgs(o: CliRunOptions): string[] {
  const args = ['--workspace', o.workspace, '--build-dir', o.buildDir, '--output', o.output, '--clean-yaml'];
  const profile: [string, string | undefined][] = [
    ['--vtune-csv', o.vtuneCsv],
    ['--vtune-loops', o.vtuneLoops],
    ['--perf-report', o.perfReport],
    ['--perf-script', o.perfScript],
  ];
  for (const [flag, value] of profile) {
    if (value) args.push(flag, value);
  }
  return args;
}

/** An optimization record that simd-lens-cli reads. */
export function isRecordFile(name: string): boolean {
  return name.endsWith('.opt.yaml') || name.endsWith('.optrpt');
}

/** Whether simd-lens.json is missing or older than the newest record (times in ms). */
export function outputOutdated(outputMtime: number | undefined, newestRecordMtime: number | undefined): boolean {
  if (newestRecordMtime === undefined) return false; // nothing to read
  return outputMtime === undefined || newestRecordMtime > outputMtime;
}
