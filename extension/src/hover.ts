// Hover tooltip (docs/SPECIFICATION.md §6.3).
import * as vscode from 'vscode';
import { hoverAnchor } from './anchor';
import type { ReportStore } from './model';
import type { RemarkEntry } from './schema';
import { readSettings } from './settings';
import { severityOf } from './severity';
import { instancesHeading, profileLine, splitMessages } from './messages';

function escapeMarkdown(text: string): string {
  return text.replace(/[\\`*_{}[\]()#+\-.!|<>~]/g, '\\$&').replace(/\r?\n/g, '  \n  ');
}

export function badge(r: RemarkEntry): string {
  switch (r.status) {
    case 'vectorized': {
      const details: string[] = [];
      if (r.vector_width !== null) details.push(`Width: ${r.vector_width}`);
      if (r.interleave_count !== null) details.push(`Interleave: ${r.interleave_count}`);
      return `✅ Vectorized${details.length ? ` (${details.join(', ')})` : ''}`;
    }
    case 'partial': {
      const total = r.instances.vectorized + r.instances.missed;
      return `◐ Partially Vectorized (${r.instances.vectorized}/${total} instances)`;
    }
    case 'missed':
      return '❌ Missed Vectorization';
  }
}

export class SimdLensHoverProvider implements vscode.HoverProvider {
  constructor(private readonly store: ReportStore) {}

  provideHover(document: vscode.TextDocument, position: vscode.Position): vscode.Hover | undefined {
    const settings = readSettings(document.uri);
    if (!settings.enabled) return undefined;
    const state = this.store.docState(document);
    if (!state) return undefined;
    // Only on the loop keyword (or the first token of an SLP line), so the
    // markers do not crowd hovers of other tokens on the same line.
    const line = document.lineAt(position.line);
    const anchor = hoverAnchor(line.text);
    if (!anchor || position.character < anchor.start || position.character >= anchor.end) return undefined;
    const remarks = (this.store.remarksByLine(state).get(position.line) ?? []).filter(
      (r) => severityOf(r, settings, state.record.profileAvailable) !== undefined,
    );
    if (remarks.length === 0) return undefined;

    const md = new vscode.MarkdownString();
    if (state.stale) {
      md.appendMarkdown(
        '$(warning) **The source changed after the build.** Rebuild to refresh these markers.\n\n---\n\n',
      );
    }
    md.supportThemeIcons = true;
    remarks.forEach((r, i) => {
      if (i > 0) md.appendMarkdown('\n\n---\n\n');
      md.appendMarkdown(`**${badge(r)}** · \`${r.pass}\`\n\n`);
      const vt = profileLine(r, state.record.profileSource);
      // Loop range, moved along with the tracked header line.
      let range = '';
      if (r.end_line !== null && r.end_line > r.line) {
        const shift = state.lines[state.record.entry.remarks.indexOf(r)] - (r.line - 1);
        range = `Loop: lines ${r.line + shift}–${r.end_line + shift}`;
      }
      if (vt || range) md.appendMarkdown(`${[vt, range].filter(Boolean).join(' · ')}\n\n`);
      const list = (messages: string[]) => {
        for (const m of messages) md.appendMarkdown(`- ${escapeMarkdown(m)}\n`);
      };
      if (r.status === 'partial') {
        // Tell which reasons belong to the instances that failed.
        const { vectorized, missed } = splitMessages(r);
        md.appendMarkdown(`*${instancesHeading('Vectorized', r.instances.vectorized, vectorized.length)}*\n\n`);
        list(vectorized);
        md.appendMarkdown(`\n*${instancesHeading('Missed', r.instances.missed, missed.length)}*\n\n`);
        list(missed);
      } else {
        list(r.messages);
      }
    });
    return new vscode.Hover(md, new vscode.Range(position.line, anchor.start, position.line, anchor.end));
  }
}
