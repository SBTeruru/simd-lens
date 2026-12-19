// Entry point: wires the report store, decorations, hover and commands.
import * as vscode from 'vscode';
import * as path from 'path';
import { Decorator } from './decorator';
import { badge, SimdLensHoverProvider } from './hover';
import { ReportStore } from './model';
import { primaryReason, profileLine } from './messages';
import { ProblemsReporter } from './problems';
import { StatusIndicator } from './status';
import { readSettings } from './settings';
import { CliRunner } from './runner';
import { disableForProject, enableForProject, installModule } from './setup';
import { compareSeverity, severityOf, type Severity } from './severity';

export function activate(context: vscode.ExtensionContext): void {
  const log = vscode.window.createOutputChannel('SIMD Lens');
  const store = new ReportStore(log);
  const decorator = new Decorator(context.extensionUri, store);
  const problems = new ProblemsReporter(store);
  const status = new StatusIndicator(store);
  const runner = new CliRunner(context, log);
  // Keep the copy that cmake.configureSettings points to in step with this version.
  void installModule(context).catch((e) => log.appendLine(`could not copy the records module: ${String(e)}`));
  const updateStatus = () => status.update();

  const refreshFor = (uri: vscode.Uri | undefined) => {
    for (const editor of vscode.window.visibleTextEditors) {
      if (!uri || editor.document.uri.toString() === uri.toString()) decorator.refresh(editor);
    }
    updateStatus();
  };

  context.subscriptions.push(
    log,
    store,
    decorator,
    problems,
    status,
    runner,
    store.onDidChange((uri) => {
      refreshFor(uri);
      problems.schedule(uri);
    }),
    vscode.window.onDidChangeVisibleTextEditors(() => refreshFor(undefined)),
    vscode.window.onDidChangeActiveTextEditor(updateStatus),
    vscode.workspace.onDidChangeConfiguration((e) => {
      if (!e.affectsConfiguration('simdLens')) return;
      refreshFor(undefined);
      problems.schedule();
    }),
    vscode.languages.registerHoverProvider({ scheme: 'file' }, new SimdLensHoverProvider(store)),
    vscode.commands.registerCommand('simdLens.toggle', async () => {
      const config = vscode.workspace.getConfiguration('simdLens');
      const inspected = config.inspect<boolean>('enabled');
      const target =
        inspected?.workspaceValue !== undefined
          ? vscode.ConfigurationTarget.Workspace
          : vscode.ConfigurationTarget.Global;
      await config.update('enabled', !config.get<boolean>('enabled', true), target);
    }),
    vscode.commands.registerCommand('simdLens.refresh', async () => {
      await store.reloadAll();
      if (!store.hasAnyReport()) {
        void vscode.window.showWarningMessage(
          'SIMD Lens: simd-lens.json was not found or could not be read. See the "SIMD Lens" output for details.',
        );
      }
    }),
    vscode.commands.registerCommand('simdLens.showHotspots', () => showHotspots(store)),
    vscode.commands.registerCommand('simdLens.runCli', async () => {
      if (await runner.runAll()) await store.reloadAll();
    }),
    vscode.commands.registerCommand('simdLens.enableForCMakeProject', () => enableForProject(context, log)),
    vscode.commands.registerCommand('simdLens.disableForCMakeProject', () => disableForProject(log)),
  );
}

/** Codicon of a quick-pick entry: hot first, then partial (half-filled circle) or missed. */
function icon(severity: Severity, partial: boolean): string {
  if (severity === 'critical') return '$(error)';
  return partial ? '$(color-mode)' : '$(warning)';
}

interface HotspotItem extends vscode.QuickPickItem {
  uri: vscode.Uri;
  line: number; // 0-based
  severity: Severity;
  cpu: number;
}

async function showHotspots(store: ReportStore): Promise<void> {
  const items: HotspotItem[] = [];
  for (const record of store.records()) {
    const settings = readSettings(record.uri);
    if (!settings.enabled) continue;
    const open = vscode.workspace.textDocuments.find((d) => d.uri.fsPath === record.uri.fsPath);
    const state = open ? store.docState(open) : undefined;
    record.entry.remarks.forEach((r, i) => {
      const severity = severityOf(r, settings, record.profileAvailable);
      if (severity === undefined || severity === 'good') return;
      const line = state ? state.lines[i] : r.line - 1;
      const relative = vscode.workspace.asRelativePath(record.uri);
      items.push({
        label: `${icon(severity, r.status === 'partial')} ${path.basename(record.uri.fsPath)}:${line + 1}`,
        description: [badge(r), r.pass, profileLine(r, record.profileSource)].filter(Boolean).join(' · '),
        detail: `${relative} — ${primaryReason(r)}`,
        uri: record.uri,
        line,
        severity,
        cpu: r.profile?.cpu_time_percent ?? -1,
      });
    });
  }
  if (items.length === 0) {
    void vscode.window.showInformationMessage(
      store.hasAnyReport() ? 'SIMD Lens: no missed vectorizations.' : 'SIMD Lens: no simd-lens.json loaded.',
    );
    return;
  }
  items.sort(
    (a, b) =>
      compareSeverity(b.severity, a.severity) ||
      b.cpu - a.cpu ||
      a.uri.fsPath.localeCompare(b.uri.fsPath) ||
      a.line - b.line,
  );
  const picked = await vscode.window.showQuickPick(items, {
    title: 'SIMD Lens: missed vectorizations',
    matchOnDescription: true,
    matchOnDetail: true,
  });
  if (!picked) return;
  const editor = await vscode.window.showTextDocument(picked.uri);
  const pos = new vscode.Position(picked.line, 0);
  editor.selection = new vscode.Selection(pos, pos);
  editor.revealRange(new vscode.Range(pos, pos), vscode.TextEditorRevealType.InCenterIfOutsideViewport);
}

export function deactivate(): void {
  // Disposables registered in activate() are released by VS Code.
}
