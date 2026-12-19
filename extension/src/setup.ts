// "Enable / Disable for This CMake Project" (docs/SPECIFICATION.md §6.6):
// points CMake Tools at the bundled records module through
// cmake.configureSettings, so that the project itself is not edited.
import * as vscode from 'vscode';
import * as fs from 'fs';
import * as path from 'path';
import { commandLineOption, disableSettings, enableSettings, MODULE_FILE, type ConfigureSettings } from './cmakeSetup';
import { resolveBuildDir, resolveJsonPath } from './model';
import { isRecordFile } from './cli';

const CMAKE_TOOLS = 'ms-vscode.cmake-tools';

/**
 * Copies the bundled records module to global storage and returns its path.
 * The extension's own folder is named after its version, so a path into it
 * would break with the next update; the global storage path does not change.
 */
export async function installModule(context: vscode.ExtensionContext): Promise<string | undefined> {
  const sources: string[] = [];
  if (context.extensionMode === vscode.ExtensionMode.Development) {
    sources.push(path.join(context.extensionPath, '..', 'cmake', MODULE_FILE)); // this repository
  }
  sources.push(path.join(context.extensionPath, 'cmake', MODULE_FILE)); // packaged copy
  for (const source of sources) {
    let bytes: Buffer;
    try {
      bytes = await fs.promises.readFile(source);
    } catch {
      continue;
    }
    const dir = context.globalStorageUri.fsPath;
    const dest = path.join(dir, MODULE_FILE);
    await fs.promises.mkdir(dir, { recursive: true });
    const current = await fs.promises.readFile(dest).catch(() => undefined);
    if (!current || !current.equals(bytes)) await fs.promises.writeFile(dest, bytes);
    return dest;
  }
  return undefined;
}

async function pickFolder(): Promise<vscode.WorkspaceFolder | undefined> {
  const folders = vscode.workspace.workspaceFolders ?? [];
  if (folders.length === 0) {
    void vscode.window.showWarningMessage('SIMD Lens: open the folder of a CMake project first.');
    return undefined;
  }
  if (folders.length === 1) return folders[0];
  return vscode.window.showWorkspaceFolderPick({ placeHolder: 'CMake project to use SIMD Lens with' });
}

/** simdLens.buildDirectory follows the build directory CMake Tools uses (presets may put it elsewhere). */
async function followCMakeToolsBuildDir(folder: vscode.WorkspaceFolder, log: vscode.OutputChannel): Promise<void> {
  let dir: unknown;
  try {
    dir = await vscode.commands.executeCommand('cmake.buildDirectory');
  } catch {
    return;
  }
  if (typeof dir !== 'string' || dir === '') return;
  const target = path.normalize(dir);
  if (path.relative(resolveBuildDir(folder), target) === '') return;
  const rel = path.relative(folder.uri.fsPath, target);
  const value = !rel.startsWith('..') && !path.isAbsolute(rel)
    ? `\${workspaceFolder}/${rel.split(path.sep).join('/')}`
    : target;
  await vscode.workspace
    .getConfiguration('simdLens', folder.uri)
    .update('buildDirectory', value, vscode.ConfigurationTarget.WorkspaceFolder);
  log.appendLine(`${folder.name}: simdLens.buildDirectory set to ${value} (the CMake Tools build directory)`);
}

export async function enableForProject(context: vscode.ExtensionContext, log: vscode.OutputChannel): Promise<void> {
  const folder = await pickFolder();
  if (!folder) return;
  const modulePath = await installModule(context);
  if (!modulePath) {
    void vscode.window.showErrorMessage(`SIMD Lens: ${MODULE_FILE} is missing from the extension.`);
    return;
  }

  if (!vscode.extensions.getExtension(CMAKE_TOOLS)) {
    const option = commandLineOption(modulePath);
    const copy = 'Copy Option';
    const picked = await vscode.window.showInformationMessage(
      `SIMD Lens: CMake Tools is not installed. Add ${option} when you configure the build, then build.`,
      copy,
    );
    if (picked === copy) await vscode.env.clipboard.writeText(option);
    return;
  }

  const cmake = vscode.workspace.getConfiguration('cmake', folder.uri);
  const current = cmake.inspect<ConfigureSettings>('configureSettings')?.workspaceFolderValue;
  const result = enableSettings(current, modulePath);
  if (result.kind === 'conflict') {
    void vscode.window.showWarningMessage(
      `SIMD Lens: cmake.configureSettings already sets CMAKE_PROJECT_INCLUDE to ${result.existing}, so it was ` +
        `not changed. include() ${modulePath} from that file instead.`,
    );
    return;
  }
  if (result.kind === 'updated') {
    await cmake.update('configureSettings', result.settings, vscode.ConfigurationTarget.WorkspaceFolder);
    log.appendLine(`${folder.name}: cmake.configureSettings.CMAKE_PROJECT_INCLUDE = ${modulePath}`);
  }

  const configure = 'Configure Now';
  const picked = await vscode.window.showInformationMessage(
    `SIMD Lens is enabled for ${folder.name}. Configure and build to see the results ` +
      '(the first build recompiles every file, because the compile command changed).',
    configure,
  );
  if (picked === configure) await vscode.commands.executeCommand('cmake.configure');
  await followCMakeToolsBuildDir(folder, log);
}

export async function disableForProject(log: vscode.OutputChannel): Promise<void> {
  const folder = await pickFolder();
  if (!folder) return;
  const cmake = vscode.workspace.getConfiguration('cmake', folder.uri);
  const next = disableSettings(cmake.inspect<ConfigureSettings>('configureSettings')?.workspaceFolderValue);
  if (next === null) {
    void vscode.window.showInformationMessage(`SIMD Lens is not enabled for ${folder.name} in cmake.configureSettings.`);
    return;
  }
  await cmake.update('configureSettings', next, vscode.ConfigurationTarget.WorkspaceFolder);
  log.appendLine(`${folder.name}: removed CMAKE_PROJECT_INCLUDE from cmake.configureSettings`);
  const removed = await removeReport(folder, log);
  // The value stays in CMakeCache.txt until the cache is deleted.
  const reconfigure = 'Delete Cache and Reconfigure';
  const picked = await vscode.window.showInformationMessage(
    `SIMD Lens is disabled for ${folder.name}: removed CMAKE_PROJECT_INCLUDE from cmake.configureSettings` +
      `${removed}. CMakeCache.txt still includes the module, and a build writes records again, until the ` +
      'cache is deleted.',
    reconfigure,
  );
  if (picked === reconfigure) await vscode.commands.executeCommand('cmake.cleanConfigure');
}

/**
 * Deletes simd-lens.json, which clears the markers, and the records in the
 * build directory, from which the CLI would otherwise write it again at the
 * next start. Returns a phrase for the message.
 */
async function removeReport(folder: vscode.WorkspaceFolder, log: vscode.OutputChannel): Promise<string> {
  const buildDir = resolveBuildDir(folder);
  let records = 0;
  try {
    for (const name of await fs.promises.readdir(buildDir, { recursive: true })) {
      if (!isRecordFile(name)) continue;
      try {
        await fs.promises.unlink(path.join(buildDir, name));
        records++;
      } catch {
        // already gone
      }
    }
  } catch {
    // no build directory
  }
  const json = resolveJsonPath(folder).fsPath;
  let report = false;
  try {
    await fs.promises.unlink(json);
    report = true;
  } catch {
    // not there
  }
  log.appendLine(`${folder.name}: deleted ${report ? json : 'no report'} and ${records} record file(s) in ${buildDir}`);
  const parts = [report ? path.basename(json) : '', records > 0 ? `${records} record file(s)` : ''].filter(Boolean);
  return parts.length > 0 ? `, and deleted ${parts.join(' and ')}` : '';
}
