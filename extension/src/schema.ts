// simd-lens.json data model (docs/SPECIFICATION.md §4.3). No vscode import:
// unit-tested with node --test.

export type Status = 'vectorized' | 'missed' | 'partial';

export type ProfileSource = 'vtune' | 'perf';

/** Profile data of one entry. Seconds and CPI come from VTune, samples from perf. */
export interface ProfileStats {
  cpu_time_sec: number | null;
  cpu_time_percent: number;
  samples: number | null;
  cpi_rate: number | null;
  /** Loop time from VTune's loop tree, functions called from the loop included (§5.4.1). */
  includes_callees: boolean;
}

export interface RemarkEntry {
  line: number; // 1-based
  column: number; // 0 = unknown
  end_line: number | null;
  status: Status;
  pass: string;
  vector_width: number | null;
  interleave_count: number | null;
  instances: { vectorized: number; missed: number };
  messages: string[];
  profile: ProfileStats | null;
}

export interface FileEntry {
  hash: string | null;
  remarks: RemarkEntry[];
}

export interface SimdLensReport {
  version: number;
  generator: string;
  generated_at: string;
  workspace_root: string;
  profile_source: ProfileSource | null;
  files: Record<string, FileEntry>;
}

export const SUPPORTED_VERSION = 2;

const STATUSES: ReadonlySet<string> = new Set(['vectorized', 'missed', 'partial']);

function isObject(v: unknown): v is Record<string, unknown> {
  return typeof v === 'object' && v !== null && !Array.isArray(v);
}

function numOrNull(v: unknown): number | null {
  return typeof v === 'number' && Number.isFinite(v) ? v : null;
}

function parseRemark(v: unknown): RemarkEntry | undefined {
  if (!isObject(v)) return undefined;
  const line = v.line;
  if (typeof line !== 'number' || !Number.isInteger(line) || line < 1) return undefined;
  if (typeof v.status !== 'string' || !STATUSES.has(v.status)) return undefined;
  const instances = isObject(v.instances) ? v.instances : {};
  let profile: ProfileStats | null = null;
  if (isObject(v.profile)) {
    profile = {
      cpu_time_sec: numOrNull(v.profile.cpu_time_sec),
      cpu_time_percent: numOrNull(v.profile.cpu_time_percent) ?? 0,
      samples: numOrNull(v.profile.samples),
      cpi_rate: numOrNull(v.profile.cpi_rate),
      includes_callees: v.profile.includes_callees === true,
    };
  }
  return {
    line,
    column: numOrNull(v.column) ?? 0,
    end_line: numOrNull(v.end_line),
    status: v.status as Status,
    pass: typeof v.pass === 'string' ? v.pass : '',
    vector_width: numOrNull(v.vector_width),
    interleave_count: numOrNull(v.interleave_count),
    instances: {
      vectorized: numOrNull(instances.vectorized) ?? 0,
      missed: numOrNull(instances.missed) ?? 0,
    },
    messages: Array.isArray(v.messages) ? v.messages.filter((m): m is string => typeof m === 'string') : [],
    profile,
  };
}

/** Parses and validates simd-lens.json. Throws on unusable input; drops malformed remarks. */
export function parseReport(text: string): SimdLensReport {
  const raw: unknown = JSON.parse(text);
  if (!isObject(raw)) throw new Error('top level is not an object');
  if (raw.version !== SUPPORTED_VERSION) {
    const hint =
      typeof raw.version === 'number' && raw.version < SUPPORTED_VERSION
        ? '; regenerate it with a newer simd-lens-cli'
        : '; update the SIMD Lens extension';
    throw new Error(`unsupported schema version ${String(raw.version)} (expected ${SUPPORTED_VERSION})${hint}`);
  }
  if (!isObject(raw.files)) throw new Error('"files" is missing');
  const files: Record<string, FileEntry> = {};
  for (const [key, value] of Object.entries(raw.files)) {
    if (!isObject(value) || !Array.isArray(value.remarks)) continue;
    const remarks = value.remarks.map(parseRemark).filter((r): r is RemarkEntry => r !== undefined);
    files[key] = { hash: typeof value.hash === 'string' ? value.hash : null, remarks };
  }
  return {
    version: SUPPORTED_VERSION,
    generator: typeof raw.generator === 'string' ? raw.generator : '',
    generated_at: typeof raw.generated_at === 'string' ? raw.generated_at : '',
    workspace_root: typeof raw.workspace_root === 'string' ? raw.workspace_root : '',
    profile_source: raw.profile_source === 'vtune' || raw.profile_source === 'perf' ? raw.profile_source : null,
    files,
  };
}
