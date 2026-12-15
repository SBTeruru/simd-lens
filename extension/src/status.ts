// Status bar (docs/SPECIFICATION.md §6.4): project-wide vectorization rate,
// resolved-hotspot rate, and a warning when the active file is stale.
import * as vscode from 'vscode';
import type { ReportStore } from './model';
import { readSettings } from './settings';
import { projectStats } from './severity';

function percent(part: number, whole: number): string {
  return whole === 0 ? '—' : `${Math.round((part / whole) * 100)}%`;
}

export class StatusIndicator implements vscode.Disposable {
  private readonly item = vscode.window.createStatusBarItem(vscode.StatusBarAlignment.Left, 50);

  constructor(private readonly store: ReportStore) {
    this.item.name = 'SIMD Lens';
    this.item.command = 'simdLens.showHotspots';
  }

  dispose(): void {
    this.item.dispose();
  }

  update(): void {
    const settings = readSettings();
    const records = [...this.store.records()];
    if (!settings.enabled || records.length === 0) {
      this.item.hide();
      return;
    }
    const stats = projectStats(
      records.map((r) => ({ remarks: r.entry.remarks, profileAvailable: r.profileAvailable })),
      settings.hotspotThresholdPercent,
    );
    const source = records.find((r) => r.profileSource)?.profileSource;
    const editor = vscode.window.activeTextEditor;
    const stale = editor ? this.store.docState(editor.document)?.stale === true : false;

    let text = `${stale ? '$(warning)' : '$(symbol-array)'} SIMD ${stats.vectorizedLoops}/${stats.loops}`;
    if (stats.hotLoops !== undefined) text += ` · Hot ${stats.hotVectorized}/${stats.hotLoops}`;
    this.item.text = text;

    const md = new vscode.MarkdownString(undefined, true);
    md.appendMarkdown('**SIMD Lens**\n\n');
    md.appendMarkdown(
      `Loops vectorized: **${stats.vectorizedLoops} / ${stats.loops}** (${percent(stats.vectorizedLoops, stats.loops)})` +
        (stats.partialLoops > 0 ? `, ${stats.partialLoops} partially` : '') +
        '\n\n',
    );
    if (stats.hotLoops !== undefined) {
      md.appendMarkdown(
        `Hot loops vectorized: **${stats.hotVectorized} / ${stats.hotLoops}** ` +
          `(${percent(stats.hotVectorized ?? 0, stats.hotLoops)}) — loops at ≥ ${settings.hotspotThresholdPercent}% CPU` +
          `${source ? ` (${source === 'vtune' ? 'VTune' : 'perf'})` : ''}\n\n`,
      );
    } else {
      md.appendMarkdown('No profile data: pass `--vtune-csv` or `--perf-report` to simd-lens-cli for hotspots.\n\n');
    }
    if (stale) md.appendMarkdown('$(warning) This file changed after the build. Rebuild to refresh its markers.\n\n');
    md.appendMarkdown('Click to list missed vectorizations.');
    this.item.tooltip = md;
    this.item.show();
  }
}
