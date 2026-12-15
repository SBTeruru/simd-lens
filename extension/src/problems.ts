// Problems panel integration (docs/SPECIFICATION.md §6.2.1): one diagnostic per
// missed / partial entry in scope (simdLens.problemsScope), anchored on the
// loop keyword.
import * as vscode from 'vscode';
import { hoverAnchor } from './anchor';
import { diagnosticMessage } from './messages';
import type { FileRecord, ReportStore } from './model';
import { readSettings } from './settings';
import { inProblems, severityOf } from './severity';

/** Files open in an editor tab, by fsPath. */
function openTabPaths(): Set<string> {
  const paths = new Set<string>();
  for (const group of vscode.window.tabGroups.all) {
    for (const tab of group.tabs) {
      if (tab.input instanceof vscode.TabInputText) paths.add(tab.input.uri.fsPath);
    }
  }
  return paths;
}

export class ProblemsReporter implements vscode.Disposable {
  private readonly collection = vscode.languages.createDiagnosticCollection('simd-lens');
  private generation = 0;
  private timer: NodeJS.Timeout | undefined;
  private pendingAll = false;
  private readonly pendingUris = new Map<string, vscode.Uri>();
  private readonly tabListener: vscode.Disposable;

  constructor(private readonly store: ReportStore) {
    // Opening or closing a tab changes which entries are in scope.
    this.tabListener = vscode.window.tabGroups.onDidChangeTabs((e) => {
      for (const tab of [...e.opened, ...e.closed]) {
        if (tab.input instanceof vscode.TabInputText) this.schedule(tab.input.uri);
      }
    });
  }

  dispose(): void {
    clearTimeout(this.timer);
    this.tabListener.dispose();
    this.collection.dispose();
  }

  /**
   * Rebuilds diagnostics after a short delay, coalescing bursts of edits:
   * only `uri`'s when given (an edit), else all of them.
   */
  schedule(uri?: vscode.Uri): void {
    if (uri) this.pendingUris.set(uri.fsPath, uri);
    else this.pendingAll = true;
    clearTimeout(this.timer);
    this.timer = setTimeout(() => {
      const all = this.pendingAll;
      const uris = [...this.pendingUris.values()];
      this.pendingAll = false;
      this.pendingUris.clear();
      if (all) void this.refresh();
      else for (const u of uris) void this.refreshOne(u);
    }, 300);
  }

  private async refreshOne(uri: vscode.Uri): Promise<void> {
    const record = [...this.store.records()].find((r) => r.uri.fsPath === uri.fsPath);
    if (!record) return;
    const generation = this.generation;
    const diagnostics = await this.diagnosticsFor(record);
    if (generation === this.generation) this.collection.set(record.uri, diagnostics);
  }

  async refresh(): Promise<void> {
    const generation = ++this.generation;
    const result: [vscode.Uri, vscode.Diagnostic[]][] = [];
    for (const record of this.store.records()) {
      const diagnostics = await this.diagnosticsFor(record);
      if (generation !== this.generation) return; // a newer refresh started
      if (diagnostics.length > 0) result.push([record.uri, diagnostics]);
    }
    this.collection.clear();
    this.collection.set(result);
  }

  private async diagnosticsFor(record: FileRecord): Promise<vscode.Diagnostic[]> {
    const settings = readSettings(record.uri);
    if (!settings.enabled || settings.problemsSeverity === 'off') return [];
    const fileOpen = openTabPaths().has(record.uri.fsPath);
    const visible = record.entry.remarks
      .map((r, i) => ({ r, i, severity: severityOf(r, settings, record.profileAvailable) }))
      .filter((x) => inProblems(x.severity, settings.problemsScope, fileOpen));
    if (visible.length === 0) return [];

    // Current lines: tracked through edits for open documents, else as built.
    const state = this.store.trackedState(record.uri);
    const open = vscode.workspace.textDocuments.find((d) => d.uri.fsPath === record.uri.fsPath);
    let lineText: (line: number) => string | undefined;
    if (open) {
      lineText = (l) => (l < open.lineCount ? open.lineAt(l).text : undefined);
    } else {
      let lines: string[] = [];
      try {
        lines = new TextDecoder('utf-8').decode(await vscode.workspace.fs.readFile(record.uri)).split(/\r?\n/);
      } catch {
        // File missing: fall back to whole-line ranges.
      }
      lineText = (l) => lines[l];
    }

    return visible.map(({ r, i, severity }) => {
      const line = state ? state.lines[i] : r.line - 1;
      const text = lineText(line);
      const anchor = text !== undefined ? hoverAnchor(text) : undefined;
      const range = anchor
        ? new vscode.Range(line, anchor.start, line, anchor.end)
        : new vscode.Range(line, 0, line, text?.length ?? 0);
      const d = new vscode.Diagnostic(
        range,
        diagnosticMessage(r, severity === 'critical'),
        // "information" keeps tabs and the explorer uncoloured: these are
        // optimization hints, not defects. "warning" raises hot loops only.
        settings.problemsSeverity === 'warning' && severity === 'critical'
          ? vscode.DiagnosticSeverity.Warning
          : vscode.DiagnosticSeverity.Information,
      );
      d.source = 'simd-lens';
      d.code = r.pass;
      return d;
    });
  }
}
