// Runs simd-lens-cli after a build (docs/SPECIFICATION.md §6.5): watches the
// build directory for optimization records and regenerates simd-lens.json.
import * as vscode from 'vscode';
import * as fs from 'fs';
import * as path from 'path';
import { execFile } from 'child_process';
import { bundledTarget, cliArgs, CLI_NAME, exeName, expandFolderPath, isRecordFile, outputOutdated } from './cli';
import { resolveJsonPath } from './model';

/** Quiet time after the last record change before the CLI runs, so that a build can finish. */
const DEBOUNCE_MS = 1500;
const TIMEOUT_MS = 5 * 60 * 1000;

interface FolderState {
  folder: vscode.WorkspaceFolder;
  watcher: vscode.FileSystemWatcher | undefined;
  timer: NodeJS.Timeout | undefined;
  running: boolean;
  /** A record changed while the CLI ran: run again when it finishes. */
  pending: boolean;
}

export function resolveBuildDir(folder: vscode.WorkspaceFolder): string {
  const configured = vscode.workspace
    .getConfiguration('simdLens', folder.uri)
    .get<string>('buildDirectory', '${workspaceFolder}/build');
  return expandFolderPath(configured || '${workspaceFolder}/build', folder.uri.fsPath);
}

export class CliRunner implements vscode.Disposable {
  private readonly folders = new Map<string, FolderState>(); // by folder URI
  private readonly disposables: vscode.Disposable[] = [];
  private warnedMissingCli = false;

  constructor(
    private readonly context: vscode.ExtensionContext,
    private readonly log: vscode.OutputChannel,
  ) {
    this.disposables.push(
      vscode.workspace.onDidChangeWorkspaceFolders(() => this.rebuild()),
      vscode.workspace.onDidChangeConfiguration((e) => {
        if (
          e.affectsConfiguration('simdLens.autoRun') ||
          e.affectsConfiguration('simdLens.buildDirectory') ||
          e.affectsConfiguration('simdLens.jsonPath')
        ) {
          this.rebuild();
        }
      }),
    );
    this.rebuild();
  }

  dispose(): void {
    for (const s of this.folders.values()) {
      clearTimeout(s.timer);
      s.watcher?.dispose();
    }
    for (const d of this.disposables) d.dispose();
  }

  /** Runs the CLI for every workspace folder now (the Run simd-lens-cli command). */
  async runAll(): Promise<boolean> {
    const results = await Promise.all([...this.folders.values()].map((s) => this.run(s, 'requested', true)));
    return results.every(Boolean);
  }

  private rebuild(): void {
    for (const s of this.folders.values()) {
      clearTimeout(s.timer);
      s.watcher?.dispose();
    }
    this.folders.clear();
    for (const folder of vscode.workspace.workspaceFolders ?? []) {
      const state: FolderState = { folder, watcher: undefined, timer: undefined, running: false, pending: false };
      this.folders.set(folder.uri.toString(), state);
      if (!vscode.workspace.getConfiguration('simdLens', folder.uri).get<boolean>('autoRun', true)) continue;
      const watcher = vscode.workspace.createFileSystemWatcher(
        new vscode.RelativePattern(vscode.Uri.file(resolveBuildDir(folder)), '**/*.{opt.yaml,optrpt}'),
        false,
        false,
        true, // --clean-yaml deletes records: deletions alone need no run
      );
      watcher.onDidCreate(() => this.schedule(state));
      watcher.onDidChange(() => this.schedule(state));
      state.watcher = watcher;
      void this.runIfOutdated(state);
    }
  }

  private schedule(state: FolderState): void {
    if (state.running) {
      state.pending = true;
      return;
    }
    clearTimeout(state.timer);
    state.timer = setTimeout(() => {
      state.timer = undefined;
      void this.run(state, 'records changed', false);
    }, DEBOUNCE_MS);
  }

  /** At startup: the build may have run while VS Code was closed. */
  private async runIfOutdated(state: FolderState): Promise<void> {
    const buildDir = resolveBuildDir(state.folder);
    const output = resolveJsonPath(state.folder).fsPath;
    let newest: number | undefined;
    try {
      const names = await fs.promises.readdir(buildDir, { recursive: true });
      for (const name of names) {
        if (!isRecordFile(name)) continue;
        try {
          const t = (await fs.promises.stat(path.join(buildDir, name))).mtimeMs;
          if (newest === undefined || t > newest) newest = t;
        } catch {
          // removed meanwhile
        }
      }
    } catch {
      return; // no build directory yet
    }
    let outputTime: number | undefined;
    try {
      outputTime = (await fs.promises.stat(output)).mtimeMs;
    } catch {
      outputTime = undefined;
    }
    if (outputOutdated(outputTime, newest)) await this.run(state, 'simd-lens.json is older than the records', false);
  }

  /** The CLI to run: the simdLens.cliPath setting, the bundled binary, or simd-lens-cli on PATH. */
  private async resolveCli(folder: vscode.WorkspaceFolder): Promise<string> {
    const configured = vscode.workspace.getConfiguration('simdLens', folder.uri).get<string>('cliPath', '');
    if (configured.trim()) return expandFolderPath(configured, folder.uri.fsPath);

    const candidates: string[] = [];
    const target = bundledTarget(process.platform, process.arch);
    if (target) candidates.push(path.join(this.context.extensionPath, 'bin', target, exeName(process.platform)));
    if (this.context.extensionMode === vscode.ExtensionMode.Development) {
      // F5 from this repository: the CLI built by `cmake --build --preset clang`.
      candidates.push(path.join(this.context.extensionPath, '..', 'build', exeName(process.platform)));
    }
    for (const c of candidates) {
      try {
        await fs.promises.access(c, fs.constants.F_OK);
        if (process.platform !== 'win32') {
          // A .vsix does not keep the executable bit.
          await fs.promises.chmod(c, 0o755).catch(() => undefined);
        }
        return c;
      } catch {
        // try the next one
      }
    }
    return CLI_NAME; // from PATH
  }

  private async run(state: FolderState, reason: string, interactive: boolean): Promise<boolean> {
    if (state.running) {
      state.pending = true;
      return true;
    }
    state.running = true;
    state.pending = false;
    const folder = state.folder;
    const config = vscode.workspace.getConfiguration('simdLens', folder.uri);
    const profile = (key: string) => expandFolderPath(config.get<string>(key, ''), folder.uri.fsPath) || undefined;
    const cli = await this.resolveCli(folder);
    const args = cliArgs({
      workspace: folder.uri.fsPath,
      buildDir: resolveBuildDir(folder),
      output: resolveJsonPath(folder).fsPath,
      vtuneCsv: profile('vtuneCsv'),
      vtuneLoops: profile('vtuneLoops'),
      perfReport: profile('perfReport'),
      perfScript: profile('perfScript'),
    });
    this.log.appendLine(`[${new Date().toLocaleTimeString()}] ${folder.name}: running ${cli} (${reason})`);

    const ok = await vscode.window.withProgress(
      { location: vscode.ProgressLocation.Window, title: 'SIMD Lens: updating' },
      () =>
        new Promise<boolean>((resolve) => {
          execFile(
            cli,
            args,
            { cwd: folder.uri.fsPath, timeout: TIMEOUT_MS, windowsHide: true, maxBuffer: 16 * 1024 * 1024 },
            (error, stdout, stderr) => {
              for (const line of `${stdout}${stderr}`.split(/\r?\n/)) {
                if (line.trim()) this.log.appendLine(`  ${line}`);
              }
              if (!error) return resolve(true);
              const code = (error as NodeJS.ErrnoException).code;
              if (code === 'ENOENT') {
                this.log.appendLine(`  ${cli} was not found. Set simdLens.cliPath to simd-lens-cli.`);
                void this.warnMissingCli(interactive);
              } else {
                this.log.appendLine(`  failed: ${error.message.split(/\r?\n/)[0]}`);
                if (interactive) {
                  void vscode.window.showErrorMessage(
                    'SIMD Lens: simd-lens-cli failed. See the "SIMD Lens" output for details.',
                  );
                }
              }
              resolve(false);
            },
          );
        }),
    );

    state.running = false;
    if (state.pending) this.schedule(state);
    return ok;
  }

  private async warnMissingCli(interactive: boolean): Promise<void> {
    if (this.warnedMissingCli && !interactive) return;
    this.warnedMissingCli = true;
    const open = 'Open Settings';
    const picked = await vscode.window.showWarningMessage(
      'SIMD Lens: simd-lens-cli is not bundled for this platform and was not found on PATH. ' +
        'Build it from the repository and set simdLens.cliPath.',
      open,
    );
    if (picked === open) {
      void vscode.commands.executeCommand('workbench.action.openSettings', 'simdLens.cliPath');
    }
  }
}
