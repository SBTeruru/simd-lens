// cmake.configureSettings edits for "Enable for This CMake Project"
// (docs/SPECIFICATION.md §6.6). No vscode import.

export const PROJECT_INCLUDE = 'CMAKE_PROJECT_INCLUDE';
export const MODULE_FILE = 'simd-lens-records.cmake';

export type ConfigureSettings = Record<string, unknown>;

/** CMake takes forward slashes on every platform; backslashes would need escaping in some places. */
export function cmakePath(p: string): string {
  return p.replace(/\\/g, '/');
}

/** Whether a CMAKE_PROJECT_INCLUDE value is a simd-lens records module (this one or an older copy). */
export function isOurModule(value: unknown): boolean {
  return typeof value === 'string' && cmakePath(value).endsWith(`/${MODULE_FILE}`);
}

export type EnableResult =
  | { kind: 'updated'; settings: ConfigureSettings }
  | { kind: 'unchanged' }
  | { kind: 'conflict'; existing: string };

/** Adds CMAKE_PROJECT_INCLUDE=<module>, keeping the other settings. A different include is not replaced. */
export function enableSettings(current: ConfigureSettings | undefined, modulePath: string): EnableResult {
  const value = cmakePath(modulePath);
  const existing = current?.[PROJECT_INCLUDE];
  if (existing === value) return { kind: 'unchanged' };
  if (existing !== undefined && existing !== '' && !isOurModule(existing)) {
    return { kind: 'conflict', existing: String(existing) };
  }
  return { kind: 'updated', settings: { ...(current ?? {}), [PROJECT_INCLUDE]: value } };
}

/** Removes our CMAKE_PROJECT_INCLUDE; undefined when nothing is left. Returns null if there is nothing to remove. */
export function disableSettings(current: ConfigureSettings | undefined): ConfigureSettings | undefined | null {
  if (!current || !isOurModule(current[PROJECT_INCLUDE])) return null;
  const { [PROJECT_INCLUDE]: _removed, ...rest } = current;
  return Object.keys(rest).length > 0 ? rest : undefined;
}

/** The configure option for builds outside CMake Tools, quoted for a POSIX shell or PowerShell. */
export function commandLineOption(modulePath: string): string {
  return `"-D${PROJECT_INCLUDE}=${cmakePath(modulePath)}"`;
}
