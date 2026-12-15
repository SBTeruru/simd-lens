// Source hash (docs/SPECIFICATION.md §5.5) and edit tracking. No vscode import.

/** FNV-1a 32-bit over the bytes, ignoring a leading UTF-8 BOM. Matches simd-lens-cli. */
export function sourceHash(bytes: Uint8Array): string {
  let start = 0;
  if (bytes.length >= 3 && bytes[0] === 0xef && bytes[1] === 0xbb && bytes[2] === 0xbf) start = 3;
  let h = 0x811c9dc5;
  for (let i = start; i < bytes.length; i++) {
    h ^= bytes[i];
    h = Math.imul(h, 0x01000193);
  }
  return 'fnv1a32:' + (h >>> 0).toString(16).padStart(8, '0');
}

/** One text replacement, in the coordinates of the document before the edit (0-based). */
export interface LineChange {
  startLine: number;
  startCharacter: number;
  endLine: number;
  endCharacter: number;
  text: string;
}

function countNewlines(text: string): number {
  let n = 0;
  for (let i = 0; i < text.length; i++) if (text.charCodeAt(i) === 10) n++;
  return n;
}

/**
 * Moves 0-based line numbers in place so they follow the edit. The changes
 * of one edit event are non-overlapping; they are applied bottom-up.
 */
export function shiftLines(lines: number[], changes: readonly LineChange[]): void {
  const ordered = [...changes].sort(
    (a, b) => b.startLine - a.startLine || b.startCharacter - a.startCharacter,
  );
  for (const c of ordered) {
    const added = countNewlines(c.text);
    const removed = c.endLine - c.startLine;
    const delta = added - removed;
    const pureInsert = c.startLine === c.endLine && c.startCharacter === c.endCharacter;
    // Whole lines inserted at the very start of a line push that line down.
    const pushesStartLine = pureInsert && c.startCharacter === 0 && c.text.endsWith('\n');
    for (let i = 0; i < lines.length; i++) {
      const l = lines[i];
      if (l > c.endLine) {
        lines[i] = l + delta;
      } else if (l > c.startLine) {
        // Inside the replaced range: keep the offset if those lines still exist.
        lines[i] = c.startLine + Math.min(l - c.startLine, added);
      } else if (l === c.startLine && pushesStartLine) {
        lines[i] = l + added;
      }
    }
  }
}
