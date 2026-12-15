// Line backgrounds, gutter icons and overview-ruler marks (docs/SPECIFICATION.md §5.2, §5.5).
import * as vscode from 'vscode';
import type { ReportStore } from './model';
import { readSettings } from './settings';
import { markerOf, MARKERS, worstMarker, type Marker } from './severity';

// Hot partial lines keep the red background of hot lines; only the icon differs.
const COLOR: Record<Marker, string> = {
  good: 'good',
  partial: 'partial',
  warning: 'warning',
  criticalPartial: 'critical',
  critical: 'critical',
};

function capitalize(s: string): string {
  return s[0].toUpperCase() + s.slice(1);
}

export class Decorator implements vscode.Disposable {
  private readonly fresh = new Map<Marker, vscode.TextEditorDecorationType>();
  private readonly stale = new Map<Marker, vscode.TextEditorDecorationType>();

  constructor(
    extensionUri: vscode.Uri,
    private readonly store: ReportStore,
  ) {
    for (const m of MARKERS) {
      const icon = vscode.Uri.joinPath(extensionUri, 'media', `${m}.svg`);
      const color = COLOR[m];
      this.fresh.set(
        m,
        vscode.window.createTextEditorDecorationType({
          isWholeLine: true,
          backgroundColor: new vscode.ThemeColor(`simdLens.${color}Background`),
          gutterIconPath: icon,
          gutterIconSize: '75%',
          overviewRulerColor: new vscode.ThemeColor(`simdLens.${color}Background`),
          overviewRulerLane: vscode.OverviewRulerLane.Left,
        }),
      );
      // Faded: lighter background, no gutter icon or ruler mark.
      this.stale.set(
        m,
        vscode.window.createTextEditorDecorationType({
          isWholeLine: true,
          backgroundColor: new vscode.ThemeColor(`simdLens.stale${capitalize(color)}Background`),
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
    const ranges = new Map<Marker, vscode.Range[]>(MARKERS.map((m) => [m, []]));
    const settings = readSettings(editor.document.uri);
    const state = settings.enabled ? this.store.docState(editor.document) : undefined;
    let stale = false;
    if (state) {
      stale = state.stale === true;
      const lastLine = editor.document.lineCount - 1;
      for (const [line, remarks] of this.store.remarksByLine(state)) {
        if (line < 0 || line > lastLine) continue;
        const marker = worstMarker(remarks.map((r) => markerOf(r, settings, state.record.profileAvailable)));
        if (marker) ranges.get(marker)!.push(new vscode.Range(line, 0, line, 0));
      }
    }
    for (const m of MARKERS) {
      editor.setDecorations((stale ? this.stale : this.fresh).get(m)!, ranges.get(m)!);
      editor.setDecorations((stale ? this.fresh : this.stale).get(m)!, []);
    }
  }
}
