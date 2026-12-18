// Picking the compiler message to summarize an entry. No vscode import.
import type { ProfileSource, RemarkEntry } from './schema';

// Messages of successful instances ("vectorized loop (...)", "SLP vectorized with cost ...").
const SUCCESS = /^vectorized |SLP vectorized/;

/**
 * The most specific failure reason, first line only: a "<summary>: <why>"
 * message beats a bare "loop not vectorized". For a vectorized entry, its
 * success message.
 */
export function primaryReason(r: RemarkEntry): string {
  const failures = r.messages.filter((m) => !SUCCESS.test(m));
  const pool = r.status === 'vectorized' || failures.length === 0 ? r.messages : failures;
  const chosen = pool.find((m) => m.includes(': ')) ?? pool[0] ?? '';
  return chosen.split(/\r?\n/, 1)[0];
}

/** Messages of a partial entry, split into those of vectorized and of missed instances. */
export function splitMessages(r: RemarkEntry): { vectorized: string[]; missed: string[] } {
  return {
    vectorized: r.messages.filter((m) => SUCCESS.test(m)),
    missed: r.messages.filter((m) => !SUCCESS.test(m)),
  };
}

/**
 * Heading over one group of a partial entry's messages: "Missed instances (2)".
 * Messages are deduplicated and one instance can give several, so when the
 * counts differ the heading says how many messages follow:
 * "Missed instances (2) — 3 messages".
 */
export function instancesHeading(kind: 'Vectorized' | 'Missed', instances: number, messages: number): string {
  const heading = `${kind} instances (${instances})`;
  if (messages === instances) return heading;
  return `${heading} — ${messages} message${messages === 1 ? '' : 's'}`;
}

/**
 * "CPU Time: 2.10s (56.9%) | CPI: 1.15" for VTune, "CPU: 49.1% · 4,910 samples (perf)" for perf.
 * Loop time from VTune's loop tree reads "(12.7% incl. callees)".
 */
export function profileLine(r: RemarkEntry, source: ProfileSource | null): string | undefined {
  const p = r.profile;
  if (!p) return undefined;
  const pct = `${p.cpu_time_percent.toFixed(1)}%${p.includes_callees ? ' incl. callees' : ''}`;
  let s = p.cpu_time_sec !== null ? `CPU Time: ${p.cpu_time_sec.toFixed(2)}s (${pct})` : `CPU: ${pct}`;
  if (p.samples !== null) s += ` · ${p.samples.toLocaleString('en-US')} samples`;
  if (p.cpi_rate !== null) s += ` | CPI: ${p.cpi_rate.toFixed(2)}`;
  if (source === 'perf') s += ' (perf)';
  return s;
}

/**
 * Problems-panel message. Hot entries say so in the text, so the panel can
 * use the Information level for all of them (docs/SPECIFICATION.md §6.2.1).
 */
export function diagnosticMessage(r: RemarkEntry, hot: boolean): string {
  const partial = r.status === 'partial';
  const what = hot
    ? partial
      ? 'Hot loop partially vectorized'
      : 'Hot loop not vectorized'
    : partial
      ? 'Partially vectorized'
      : 'Missed vectorization';
  const cpu = r.profile ? ` (CPU ${r.profile.cpu_time_percent.toFixed(1)}%)` : '';
  const reason = primaryReason(r);
  return `${what}${cpu}${reason ? `: ${reason}` : ''}`;
}
