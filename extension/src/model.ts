// Loads simd-lens.json per workspace folder, matches documents to file
// entries, checks source hashes and keeps line numbers in step with edits.
import * as vscode from 'vscode';
import * as path from 'path';
import { parseReport, type FileEntry, type ProfileSource, type RemarkEntry, type SimdLensReport } from './schema';
import { lookupKey, resolveKey, toHostForm } from './paths';
import { shiftLines, sourceHash } from './tracking';
import { expandFolderPath } from './cli';

const WINDOWS = process.platform === 'win32';

export interface FileRecord {
  /** Absolute file URI the entry refers to. */
  uri: vscode.Uri;
  entry: FileEntry;
  profileSource: ProfileSource | null;
  profileAvailable: boolean;
}

/** Per-document view of a FileRecord: current (tracked) lines and staleness. */
export interface DocState {
  record: FileRecord;
  /** 0-based current line of each remark, parallel to record.entry.remarks. */
  lines: number[];
  /** undefined while the hash check is pending. */
  stale: boolean | undefined;
}

interface LoadedReport {
  folder: vscode.WorkspaceFolder;
  jsonUri: vscode.Uri;
  report: SimdLensReport | undefined;
  watcher: vscode.FileSystemWatcher;
}

function docKey(uri: vscode.Uri): string {
  return lookupKey(toHostForm(uri.fsPath, WINDOWS), WINDOWS);
}

/** The build directory searched for records (simdLens.buildDirectory). */
export function resolveBuildDir(folder: vscode.WorkspaceFolder): string {
  const configured = vscode.workspace
    .getConfiguration('simdLens', folder.uri)
    .get<string>('buildDirectory', '${workspaceFolder}/build');
  return expandFolderPath(configured || '${workspaceFolder}/build', folder.uri.fsPath);
}

/** simdLens.jsonPath, or <build directory>/simd-lens.json when it is empty. */
export function resolveJsonPath(folder: vscode.WorkspaceFolder): vscode.Uri {
  const configured = vscode.workspace.getConfiguration('simdLens', folder.uri).get<string>('jsonPath', '');
  // expandFolderPath normalizes ".." so the file watcher gets a clean directory.
  const expanded = expandFolderPath(configured, folder.uri.fsPath);
  return vscode.Uri.file(expanded || path.join(resolveBuildDir(folder), 'simd-lens.json'));
}

export class ReportStore implements vscode.Disposable {
  private readonly reports = new Map<string, LoadedReport>(); // by folder URI
  private files = new Map<string, FileRecord>(); // by docKey
  private readonly docs = new Map<string, DocState>(); // by docKey
  private readonly reloadTimers = new Map<string, NodeJS.Timeout>();
  private readonly emitter = new vscode.EventEmitter<vscode.Uri | undefined>();
  private readonly disposables: vscode.Disposable[] = [];

  /** Fires with a document URI when only that document changed, or undefined for everything. */
  readonly onDidChange = this.emitter.event;

  constructor(private readonly log: vscode.OutputChannel) {
    this.disposables.push(
      this.emitter,
      vscode.workspace.onDidChangeWorkspaceFolders(() => this.rebuildWatchers()),
      vscode.workspace.onDidChangeConfiguration((e) => {
        if (e.affectsConfiguration('simdLens.jsonPath') || e.affectsConfiguration('simdLens.buildDirectory')) {
          this.rebuildWatchers();
        }
      }),
      vscode.workspace.onDidChangeTextDocument((e) => this.onEdit(e)),
      vscode.workspace.onDidSaveTextDocument((d) => this.checkHash(d.uri)),
      vscode.workspace.onDidCloseTextDocument((d) => this.docs.delete(docKey(d.uri))),
    );
    this.rebuildWatchers();
  }

  dispose(): void {
    for (const t of this.reloadTimers.values()) clearTimeout(t);
    for (const r of this.reports.values()) r.watcher.dispose();
    for (const d of this.disposables) d.dispose();
  }

  /** Re-reads every simd-lens.json. */
  async reloadAll(): Promise<void> {
    await Promise.all([...this.reports.values()].map((r) => this.load(r)));
    this.reindex();
  }

  /** Every file record, for project-wide lists. */
  records(): Iterable<FileRecord> {
    return this.files.values();
  }

  hasAnyReport(): boolean {
    return [...this.reports.values()].some((r) => r.report !== undefined);
  }

  /** Tracked state for an open document, or undefined if the report has nothing for it. */
  docState(document: vscode.TextDocument): DocState | undefined {
    const key = docKey(document.uri);
    const existing = this.docs.get(key);
    if (existing) return existing;
    const record = this.files.get(key);
    if (!record) return undefined;
    const state: DocState = {
      record,
      lines: record.entry.remarks.map((r) => r.line - 1),
      stale: undefined,
    };
    this.docs.set(key, state);
    void this.checkHash(document.uri);
    return state;
  }

  /** Tracked state of a file if its document is open and has been displayed. */
  trackedState(uri: vscode.Uri): DocState | undefined {
    return this.docs.get(docKey(uri));
  }

  /** Remarks of a document grouped by their current 0-based line. */
  remarksByLine(state: DocState): Map<number, RemarkEntry[]> {
    const byLine = new Map<number, RemarkEntry[]>();
    state.record.entry.remarks.forEach((r, i) => {
      const line = state.lines[i];
      const list = byLine.get(line);
      if (list) list.push(r);
      else byLine.set(line, [r]);
    });
    return byLine;
  }

  private rebuildWatchers(): void {
    for (const r of this.reports.values()) r.watcher.dispose();
    this.reports.clear();
    for (const folder of vscode.workspace.workspaceFolders ?? []) {
      const jsonUri = resolveJsonPath(folder);
      const watcher = vscode.workspace.createFileSystemWatcher(
        new vscode.RelativePattern(vscode.Uri.file(path.dirname(jsonUri.fsPath)), path.basename(jsonUri.fsPath)),
      );
      const loaded: LoadedReport = { folder, jsonUri, report: undefined, watcher };
      const schedule = () => this.scheduleReload(loaded);
      watcher.onDidCreate(schedule);
      watcher.onDidChange(schedule);
      watcher.onDidDelete(schedule);
      this.reports.set(folder.uri.toString(), loaded);
    }
    void this.reloadAll();
  }

  private scheduleReload(loaded: LoadedReport): void {
    const key = loaded.folder.uri.toString();
    clearTimeout(this.reloadTimers.get(key));
    this.reloadTimers.set(
      key,
      setTimeout(() => {
        this.reloadTimers.delete(key);
        void this.load(loaded).then(() => this.reindex());
      }, 200),
    );
  }

  private async load(loaded: LoadedReport): Promise<void> {
    let bytes: Uint8Array;
    try {
      bytes = await vscode.workspace.fs.readFile(loaded.jsonUri);
    } catch {
      this.log.appendLine(
        loaded.report
          ? `${loaded.jsonUri.fsPath}: removed`
          : `${loaded.jsonUri.fsPath}: not found yet (build with optimization records, or set simdLens.buildDirectory)`,
      );
      loaded.report = undefined;
      return;
    }
    try {
      loaded.report = parseReport(new TextDecoder('utf-8').decode(bytes));
      const n = Object.keys(loaded.report.files).length;
      this.log.appendLine(
        `${loaded.jsonUri.fsPath}: loaded ${n} file(s), generated ${loaded.report.generated_at}`,
      );
    } catch (e) {
      loaded.report = undefined;
      this.log.appendLine(`${loaded.jsonUri.fsPath}: ${e instanceof Error ? e.message : String(e)}`);
    }
  }

  private reindex(): void {
    const files = new Map<string, FileRecord>();
    for (const { report } of this.reports.values()) {
      if (!report) continue;
      for (const [key, entry] of Object.entries(report.files)) {
        const abs = resolveKey(key, report.workspace_root, WINDOWS);
        const k = lookupKey(abs, WINDOWS);
        if (!files.has(k)) {
          files.set(k, {
            uri: vscode.Uri.file(abs),
            entry,
            profileSource: report.profile_source,
            profileAvailable: report.profile_source !== null,
          });
        }
      }
    }
    this.files = files;
    this.docs.clear(); // tracking restarts from the new build's line numbers
    this.emitter.fire(undefined);
  }

  private onEdit(e: vscode.TextDocumentChangeEvent): void {
    if (e.contentChanges.length === 0) return;
    const state = this.docs.get(docKey(e.document.uri));
    if (!state) return;
    shiftLines(
      state.lines,
      e.contentChanges.map((c) => ({
        startLine: c.range.start.line,
        startCharacter: c.range.start.character,
        endLine: c.range.end.line,
        endCharacter: c.range.end.character,
        text: c.text,
      })),
    );
    this.emitter.fire(e.document.uri);
  }

  private async checkHash(uri: vscode.Uri): Promise<void> {
    const state = this.docs.get(docKey(uri));
    if (!state) return;
    const expected = state.record.entry.hash;
    let stale = false;
    if (expected) {
      try {
        stale = sourceHash(await vscode.workspace.fs.readFile(uri)) !== expected;
      } catch {
        stale = false; // unreadable: nothing to compare against
      }
    }
    if (this.docs.get(docKey(uri)) !== state || state.stale === stale) return;
    state.stale = stale;
    if (stale) this.log.appendLine(`${uri.fsPath}: source changed since the build (hash mismatch)`);
    this.emitter.fire(uri);
  }
}
