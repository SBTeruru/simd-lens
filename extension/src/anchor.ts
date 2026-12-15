// Where on a marked line the hover appears (docs/SPECIFICATION.md §6.3).
// No vscode import.

export interface ColumnRange {
  start: number; // 0-based, inclusive
  end: number; // exclusive
}

/** Replaces comments and string/char literals with spaces, keeping column positions. */
function maskNonCode(line: string): string {
  const out = line.split('');
  let i = 0;
  while (i < line.length) {
    const c = line[i];
    const next = line[i + 1];
    if (c === '/' && next === '/') {
      for (let j = i; j < line.length; j++) out[j] = ' ';
      break;
    }
    if (c === '/' && next === '*') {
      const close = line.indexOf('*/', i + 2);
      const end = close < 0 ? line.length : close + 2;
      for (let j = i; j < end; j++) out[j] = ' ';
      i = end;
      continue;
    }
    if (c === '"' || c === "'") {
      let j = i + 1;
      while (j < line.length && line[j] !== c) j += line[j] === '\\' ? 2 : 1;
      const end = Math.min(j + 1, line.length);
      for (let k = i; k < end; k++) out[k] = ' ';
      i = end;
      continue;
    }
    i++;
  }
  return out.join('');
}

/**
 * The hover target on a marked line: the first loop keyword (for / while / do)
 * outside comments and literals, or else the first token of the line.
 * Returns undefined for a line with no code.
 */
export function hoverAnchor(line: string): ColumnRange | undefined {
  const code = maskNonCode(line);
  const loop = /\b(for|while|do)\b/.exec(code);
  if (loop) return { start: loop.index, end: loop.index + loop[0].length };
  const token = /[A-Za-z_]\w*|\S/.exec(code);
  if (token) return { start: token.index, end: token.index + token[0].length };
  return undefined;
}
