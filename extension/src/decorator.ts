// Line backgrounds, gutter icons and overview-ruler marks (docs/SPECIFICATION.md §5.2, §5.5).
import * as vscode from 'vscode';
import type { ReportStore } from './model';
import { readSettings } from './settings';
import { severityOf, worst, type Severity } from './severity';

const SEVERITIES: readonly Severity[] = ['good', 'warning', 'critical'];

function capitalize(s: string): string {
  return s[0].toUpperCase() + s.slice(1);
}

export class Decorator implements vscode.Disposable {
  private readonly fresh = new Map<Severity, vscode.TextEditorDecorationType>();
  private readonly stale = new Map<Severity, vscode.TextEditorDecorationType>();

  constructor(
    extensionUri: vscode.Uri,
    private readonly store: ReportStore,
  ) {
    for (const s of SEVERITIES) {
      const icon = vscode.Uri.joinPath(extensionUri, 'media', `${s}.svg`);
      this.fresh.set(
        s,
        vscode.window.createTextEditorDecorationType({
          isWholeLine: true,
          backgroundColor: new vscode.ThemeColor(`simdLens.${s}Background`),
          gutterIconPath: icon,
          gutterIconSize: '75%',
          overviewRulerColor: new vscode.ThemeColor(`simdLens.${s}Background`),
          overviewRulerLane: vscode.OverviewRulerLane.Left,
        }),
      );
      // Faded: lighter background, no gutter icon or ruler mark.
      this.stale.set(
        s,
        vscode.window.createTextEditorDecorationType({
          isWholeLine: true,
          backgroundColor: new vscode.ThemeColor(`simdLens.stale${capitalize(s)}Background`),
        }),
      );
    }
  }

  dispose(): void {
    for (const t of [...this.fresh.values(), ...this.stale.values()]) t.dispose();
  }

  refreshAll(): void {
    for (const editor of vscode.window.visibleTextEditors) this.refresh(editor);
  }

  refresh(editor: vscode.TextEditor): void {
    const ranges = new Map<Severity, vscode.Range[]>(SEVERITIES.map((s) => [s, []]));
    const settings = readSettings(editor.document.uri);
    const state = settings.enabled ? this.store.docState(editor.document) : undefined;
    let stale = false;
    if (state) {
      stale = state.stale === true;
      const lastLine = editor.document.lineCount - 1;
      for (const [line, remarks] of this.store.remarksByLine(state)) {
        if (line < 0 || line > lastLine) continue;
        const sev = worst(remarks.map((r) => severityOf(r, settings, state.record.profileAvailable)));
        if (sev) ranges.get(sev)!.push(new vscode.Range(line, 0, line, 0));
      }
    }
    for (const s of SEVERITIES) {
      editor.setDecorations((stale ? this.stale : this.fresh).get(s)!, ranges.get(s)!);
      editor.setDecorations((stale ? this.fresh : this.stale).get(s)!, []);
    }
  }
}
