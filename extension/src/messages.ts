// Picking the compiler message to summarize an entry. No vscode import.
import type { RemarkEntry } from './schema';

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
