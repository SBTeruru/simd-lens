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
  vtuneAvailable: boolean,
): Severity | undefined {
  if (remark.status === 'vectorized') return 'good';
  if (remark.status === 'missed' && remark.pass === 'slp-vectorizer' && !settings.showSlpMissed) {
    return undefined;
  }
  const pct = remark.vtune?.cpu_time_percent;
  if (pct !== undefined && pct >= settings.hotspotThresholdPercent) return 'critical';
  if (settings.hideColdWarnings && vtuneAvailable) return undefined;
  return 'warning';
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
  vtuneAvailable: boolean,
): Summary {
  const s: Summary = { vectorized: 0, missed: 0, partial: 0, critical: 0, warning: 0 };
  for (const r of remarks) {
    const sev = severityOf(r, settings, vtuneAvailable);
    if (sev === undefined) continue;
    s[r.status] += 1;
    if (sev === 'critical') s.critical += 1;
    if (sev === 'warning') s.warning += 1;
  }
  return s;
}
