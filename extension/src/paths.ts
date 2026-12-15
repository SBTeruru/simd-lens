// Path handling mirroring simd-lens-cli's normalizer (docs/SPECIFICATION.md §5.1).
// No vscode import.
import * as path from 'path';

const DRIVE = /^([A-Za-z]):(\/|$)/;
const WSL_MOUNT = /^\/mnt\/([A-Za-z])(\/|$)/;

/** '\' -> '/', then /mnt/<d>/ <-> <D>:/ toward the host's form; normalizes '.', '..'. */
export function toHostForm(p: string, windowsHost: boolean): string {
  let s = p.replace(/\\/g, '/');
  if (windowsHost) {
    const m = WSL_MOUNT.exec(s);
    if (m) s = `${m[1].toUpperCase()}:/${s.slice(m[0].length)}`;
    const d = DRIVE.exec(s);
    if (d) s = d[1].toUpperCase() + s.slice(1);
  } else {
    const d = DRIVE.exec(s);
    if (d) s = `/mnt/${d[1].toLowerCase()}/${s.slice(d[0].length)}`;
  }
  s = path.posix.normalize(s);
  if (s.length > 1 && s.endsWith('/') && !/^[A-Za-z]:\/$/.test(s)) s = s.slice(0, -1);
  return s;
}

export function isAbsolute(p: string): boolean {
  return p.startsWith('/') || DRIVE.test(p);
}

/** Absolute host-form path of a simd-lens.json file key. */
export function resolveKey(key: string, workspaceRoot: string, windowsHost: boolean): string {
  const k = key.replace(/\\/g, '/');
  if (isAbsolute(k)) return toHostForm(k, windowsHost);
  return toHostForm(path.posix.join(toHostForm(workspaceRoot, windowsHost), k), windowsHost);
}

/** Map key used to match an absolute path regardless of case on Windows. */
export function lookupKey(absHostPath: string, windowsHost: boolean): string {
  return windowsHost ? absHostPath.toLowerCase() : absHostPath;
}
