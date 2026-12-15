// simd-lens.json data model (docs/SPECIFICATION.md §4.3). No vscode import:
// unit-tested with node --test.

export type Status = 'vectorized' | 'missed' | 'partial';

export interface VTuneStats {
  cpu_time_sec: number;
  cpu_time_percent: number;
  cpi_rate: number | null;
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
  vtune: VTuneStats | null;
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
  vtune_available: boolean;
  files: Record<string, FileEntry>;
}

export const SUPPORTED_VERSION = 1;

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
  let vtune: VTuneStats | null = null;
  if (isObject(v.vtune)) {
    vtune = {
      cpu_time_sec: numOrNull(v.vtune.cpu_time_sec) ?? 0,
      cpu_time_percent: numOrNull(v.vtune.cpu_time_percent) ?? 0,
      cpi_rate: numOrNull(v.vtune.cpi_rate),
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
    vtune,
  };
}

/** Parses and validates simd-lens.json. Throws on unusable input; drops malformed remarks. */
export function parseReport(text: string): SimdLensReport {
  const raw: unknown = JSON.parse(text);
  if (!isObject(raw)) throw new Error('top level is not an object');
  if (raw.version !== SUPPORTED_VERSION) {
    throw new Error(`unsupported schema version ${String(raw.version)} (expected ${SUPPORTED_VERSION})`);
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
    vtune_available: raw.vtune_available === true,
    files,
  };
}
