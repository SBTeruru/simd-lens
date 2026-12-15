// Severity rules (docs/SPECIFICATION.md §5.2). Computed here, not in the CLI,
// so threshold changes apply without rebuilding. No vscode import.
import type { RemarkEntry } from './schema';

export type Severity = 'good' | 'warning' | 'critical';

export interface SeveritySettings {
  hotspotThresholdPercent: number;
  hideColdWarnings: boolean;
  showSlpMissed: boolean;
}

const RANK: Record<Severity, number> = { good: 0, warning: 1, critical: 2 };

/** Severity of one entry, or undefined when the entry is hidden by the settings. */
export function severityOf(
  remark: RemarkEntry,
  settings: SeveritySettings,
  profileAvailable: boolean,
): Severity | undefined {
  if (remark.status === 'vectorized') return 'good';
  if (remark.status === 'missed' && remark.pass === 'slp-vectorizer' && !settings.showSlpMissed) {
    return undefined;
  }
  const pct = remark.profile?.cpu_time_percent;
  if (pct !== undefined && pct >= settings.hotspotThresholdPercent) return 'critical';
  if (settings.hideColdWarnings && profileAvailable) return undefined;
  return 'warning';
}

/**
 * What the editor draws for an entry: its severity, with partial entries
 * (some instances vectorized, some not) told apart from missed ones.
 */
export type Marker = 'good' | 'partial' | 'warning' | 'criticalPartial' | 'critical';

/** Heaviest first wins on a shared line: hot missed > hot partial > missed > partial > good. */
const MARKER_RANK: Record<Marker, number> = { good: 0, partial: 1, warning: 2, criticalPartial: 3, critical: 4 };

export const MARKERS: readonly Marker[] = ['good', 'partial', 'warning', 'criticalPartial', 'critical'];

export function markerOf(
  remark: RemarkEntry,
  settings: SeveritySettings,
  profileAvailable: boolean,
): Marker | undefined {
  const severity = severityOf(remark, settings, profileAvailable);
  if (severity === undefined || severity === 'good' || remark.status !== 'partial') return severity;
  return severity === 'critical' ? 'criticalPartial' : 'partial';
}

export function worstMarker(markers: Iterable<Marker | undefined>): Marker | undefined {
  let result: Marker | undefined;
  for (const m of markers) {
    if (m !== undefined && (result === undefined || MARKER_RANK[m] > MARKER_RANK[result])) result = m;
  }
  return result;
}

/**
 * Which entries go to the Problems panel (docs/SPECIFICATION.md §6.2.1).
 * - hotAndOpenFiles: hot (critical) entries everywhere, the rest only for
 *   files open in an editor tab. Without a profile nothing is hot, so this is
 *   "open files only": a large project can have hundreds of missed loops.
 * - all: every warning / critical entry.
 * - hot: critical entries only.
 */
export type ProblemsScope = 'hotAndOpenFiles' | 'all' | 'hot';

export function inProblems(severity: Severity | undefined, scope: ProblemsScope, fileOpen: boolean): boolean {
  if (severity !== 'warning' && severity !== 'critical') return false;
  if (scope === 'all' || severity === 'critical') return true;
  return scope === 'hotAndOpenFiles' && fileOpen;
}

/** The heaviest of several severities (critical > warning > good). */
export function worst(severities: Iterable<Severity | undefined>): Severity | undefined {
  let result: Severity | undefined;
  for (const s of severities) {
    if (s !== undefined && (result === undefined || RANK[s] > RANK[result])) result = s;
  }
  return result;
}

export function compareSeverity(a: Severity, b: Severity): number {
  return RANK[a] - RANK[b];
}

export interface Summary {
  vectorized: number;
  missed: number;
  partial: number;
  critical: number;
  warning: number;
}

/** Project-wide counts using the same settings as the markers. */
export function summarize(
  remarks: Iterable<RemarkEntry>,
  settings: SeveritySettings,
  profileAvailable: boolean,
): Summary {
  const s: Summary = { vectorized: 0, missed: 0, partial: 0, critical: 0, warning: 0 };
  for (const r of remarks) {
    const sev = severityOf(r, settings, profileAvailable);
    if (sev === undefined) continue;
    s[r.status] += 1;
    if (sev === 'critical') s.critical += 1;
    if (sev === 'warning') s.warning += 1;
  }
  return s;
}

export interface ProjectStats {
  /** loop-vectorize entries (SLP is straight-line code, not loops). */
  loops: number;
  vectorizedLoops: number;
  partialLoops: number;
  /** Loops at or above the hotspot threshold; undefined without profile data. */
  hotLoops?: number;
  hotVectorized?: number;
}

/**
 * Status-bar figures (docs/SPECIFICATION.md §6.4): the share of loops that
 * vectorized, and of hot loops that vectorized ("resolved hotspots").
 */
export function projectStats(
  records: Iterable<{ remarks: readonly RemarkEntry[]; profileAvailable: boolean }>,
  hotspotThresholdPercent: number,
): ProjectStats {
  const s: ProjectStats = { loops: 0, vectorizedLoops: 0, partialLoops: 0 };
  for (const rec of records) {
    if (rec.profileAvailable && s.hotLoops === undefined) {
      s.hotLoops = 0;
      s.hotVectorized = 0;
    }
    for (const r of rec.remarks) {
      if (r.pass !== 'loop-vectorize') continue;
      s.loops += 1;
      if (r.status === 'vectorized') s.vectorizedLoops += 1;
      if (r.status === 'partial') s.partialLoops += 1;
      if (rec.profileAvailable && r.profile && r.profile.cpu_time_percent >= hotspotThresholdPercent) {
        s.hotLoops! += 1;
        if (r.status === 'vectorized') s.hotVectorized! += 1;
      }
    }
  }
  return s;
}
