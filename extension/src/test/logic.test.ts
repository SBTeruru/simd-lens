// Unit tests for the vscode-independent modules: node --test out/test/
import { test } from 'node:test';
import * as assert from 'node:assert/strict';
import { parseReport, type RemarkEntry } from '../schema';
import {
  inProblems,
  markerOf,
  projectStats,
  severityOf,
  summarize,
  worst,
  worstMarker,
  type SeveritySettings,
} from '../severity';
import { shiftLines, sourceHash, type LineChange } from '../tracking';
import { lookupKey, resolveKey, toHostForm } from '../paths';
import { hoverAnchor } from '../anchor';
import { bundledTarget, cliArgs, exeName, expandFolderPath, isRecordFile, outputOutdated } from '../cli';
import * as nodePath from 'node:path';
import { cmakePath, commandLineOption, disableSettings, enableSettings, isOurModule } from '../cmakeSetup';
import { diagnosticMessage, instancesHeading, primaryReason, profileLine, splitMessages } from '../messages';

test('diagnosticMessage marks hot loops in the text', () => {
  const reason = 'loop not vectorized: cannot identify array bounds';
  const hotMissed = remark({ messages: ['loop not vectorized', reason], profile: vt(75.87) });
  assert.equal(diagnosticMessage(hotMissed, true), `Hot loop not vectorized (CPU 75.9%): ${reason}`);
  assert.equal(diagnosticMessage(hotMissed, false), `Missed vectorization (CPU 75.9%): ${reason}`);
  assert.equal(
    diagnosticMessage(remark({ status: 'partial', messages: ['vectorized loop (vectorization width: 8, interleaved count: 4)', 'loop not vectorized'], profile: vt(9.88) }), true),
    'Hot loop partially vectorized (CPU 9.9%): loop not vectorized',
  );
  assert.equal(diagnosticMessage(remark({ messages: [] }), false), 'Missed vectorization');
});

test('projectStats counts loops and resolved hotspots', () => {
  const hot = (status: 'vectorized' | 'missed' | 'partial', pct: number) => remark({ status, profile: vt(pct) });
  const s = projectStats(
    [
      {
        profileAvailable: true,
        remarks: [hot('vectorized', 20), hot('missed', 30), hot('partial', 6), hot('vectorized', 1), remark({ status: 'missed' }),
          remark({ pass: 'slp-vectorizer', status: 'vectorized' })],
      },
    ],
    5,
  );
  assert.deepEqual(s, { loops: 5, vectorizedLoops: 2, partialLoops: 1, hotLoops: 3, hotVectorized: 1 });
  const noProfile = projectStats([{ profileAvailable: false, remarks: [remark({ status: 'vectorized' })] }], 5);
  assert.deepEqual(noProfile, { loops: 1, vectorizedLoops: 1, partialLoops: 0 });
});

test('profileLine formats VTune and perf data', () => {
  assert.equal(
    profileLine(
      remark({ profile: { cpu_time_sec: 2.1, cpu_time_percent: 56.94, samples: null, cpi_rate: 1.15, includes_callees: false } }),
      'vtune',
    ),
    'CPU Time: 2.10s (56.9%) | CPI: 1.15',
  );
  assert.equal(
    profileLine(
      remark({ profile: { cpu_time_sec: 0.0471, cpu_time_percent: 12.75, samples: null, cpi_rate: null, includes_callees: true } }),
      'vtune',
    ),
    'CPU Time: 0.05s (12.8% incl. callees)',
  );
  assert.equal(
    profileLine(
      remark({ profile: { cpu_time_sec: null, cpu_time_percent: 49.1, samples: 4910, cpi_rate: null, includes_callees: false } }),
      'perf',
    ),
    'CPU: 49.1% · 4,910 samples (perf)',
  );
  assert.equal(profileLine(remark({}), null), undefined);
});

test('splitMessages separates the instances of a partial entry', () => {
  const r = remark({
    status: 'partial',
    messages: ['vectorized loop (vectorization width: 8, interleaved count: 4)', 'loop not vectorized', 'loop not vectorized: call instruction cannot be vectorized'],
  });
  assert.deepEqual(splitMessages(r), {
    vectorized: ['vectorized loop (vectorization width: 8, interleaved count: 4)'],
    missed: ['loop not vectorized', 'loop not vectorized: call instruction cannot be vectorized'],
  });
});

test('instancesHeading adds the message count only when it differs', () => {
  assert.equal(instancesHeading('Vectorized', 2, 1), 'Vectorized instances (2) — 1 message');
  assert.equal(instancesHeading('Missed', 2, 3), 'Missed instances (2) — 3 messages');
  assert.equal(instancesHeading('Missed', 1, 1), 'Missed instances (1)');
});

test('primaryReason prefers the specific failure, first line only', () => {
  const partial = remark({
    status: 'partial',
    messages: [
      'vectorized loop (vectorization width: 8, interleaved count: 4)',
      'loop not vectorized',
      'loop not vectorized: call instruction cannot be vectorized',
    ],
  });
  assert.equal(primaryReason(partial), 'loop not vectorized: call instruction cannot be vectorized');
  assert.equal(
    primaryReason(remark({ messages: ['loop not vectorized', 'loop not vectorized: unsafe deps.\nBackward dependence at C:/x.cpp:36:0'] })),
    'loop not vectorized: unsafe deps.',
  );
  assert.equal(primaryReason(remark({ messages: ['loop not vectorized'] })), 'loop not vectorized');
  assert.equal(
    primaryReason(remark({ status: 'vectorized', messages: ['vectorized loop (vectorization width: 8, interleaved count: 4)'] })),
    'vectorized loop (vectorization width: 8, interleaved count: 4)',
  );
  assert.equal(primaryReason(remark({ messages: [] })), '');
});

test('hoverAnchor picks the loop keyword, else the first token', () => {
  assert.deepEqual(hoverAnchor('    for (std::size_t i = 0; i < n; ++i) {'), { start: 4, end: 7 });
  assert.deepEqual(hoverAnchor('    while (i < n) {'), { start: 4, end: 9 });
  assert.deepEqual(hoverAnchor('  do {'), { start: 2, end: 4 });
  assert.deepEqual(hoverAnchor('  } while (x);'), { start: 4, end: 9 });
  // Keyword-like identifiers, comments and strings are not loop keywords.
  assert.deepEqual(hoverAnchor('  for_each(v); // for'), { start: 2, end: 10 });
  assert.deepEqual(hoverAnchor('  log("for", x); /* while */ for (;;)'), { start: 29, end: 32 });
  // SLP line: first token.
  assert.deepEqual(hoverAnchor('    r[0] = p[0] * q[0] + 1.0;'), { start: 4, end: 5 });
  assert.deepEqual(hoverAnchor('    *out = 1;'), { start: 4, end: 5 });
  assert.equal(hoverAnchor('   // only a comment'), undefined);
  assert.equal(hoverAnchor(''), undefined);
});

const defaults: SeveritySettings = { hotspotThresholdPercent: 5, hideColdWarnings: false, showSlpMissed: false };

function remark(over: Partial<RemarkEntry>): RemarkEntry {
  return {
    line: 1,
    column: 0,
    end_line: null,
    status: 'missed',
    pass: 'loop-vectorize',
    vector_width: null,
    interleave_count: null,
    instances: { vectorized: 0, missed: 1 },
    messages: [],
    profile: null,
    ...over,
  };
}

const vt = (pct: number) => ({ cpu_time_sec: 1, cpu_time_percent: pct, samples: null, cpi_rate: null, includes_callees: false });

test('inProblems limits the Problems panel by scope', () => {
  // Default: hot loops everywhere, everything else only in open files.
  assert.equal(inProblems('critical', 'hotAndOpenFiles', false), true);
  assert.equal(inProblems('warning', 'hotAndOpenFiles', false), false);
  assert.equal(inProblems('warning', 'hotAndOpenFiles', true), true);
  assert.equal(inProblems('warning', 'all', false), true);
  assert.equal(inProblems('warning', 'hot', true), false);
  assert.equal(inProblems('critical', 'hot', false), true);
  // Vectorized and hidden entries never go to the panel.
  assert.equal(inProblems('good', 'all', true), false);
  assert.equal(inProblems(undefined, 'all', true), false);
});

test('markerOf tells partial entries apart, worstMarker ranks them', () => {
  const partial = { status: 'partial' as const, instances: { vectorized: 1, missed: 1 } };
  assert.equal(markerOf(remark(partial), defaults, false), 'partial');
  assert.equal(markerOf(remark({ ...partial, profile: vt(4) }), defaults, true), 'partial');
  assert.equal(markerOf(remark({ ...partial, profile: vt(30) }), defaults, true), 'criticalPartial');
  assert.equal(markerOf(remark({}), defaults, false), 'warning');
  assert.equal(markerOf(remark({ profile: vt(30) }), defaults, true), 'critical');
  assert.equal(markerOf(remark({ status: 'vectorized' }), defaults, false), 'good');
  // Hidden by hideColdWarnings: no marker, as for missed entries.
  assert.equal(markerOf(remark({ ...partial, profile: vt(1) }), { ...defaults, hideColdWarnings: true }, true), undefined);

  assert.equal(worstMarker(['good', 'partial']), 'partial');
  assert.equal(worstMarker(['partial', 'warning']), 'warning');
  assert.equal(worstMarker(['warning', 'criticalPartial']), 'criticalPartial');
  assert.equal(worstMarker(['criticalPartial', 'critical', undefined]), 'critical');
  assert.equal(worstMarker([undefined]), undefined);
});

test('severity follows the spec table', () => {
  assert.equal(severityOf(remark({ status: 'vectorized', profile: vt(90) }), defaults, true), 'good');
  assert.equal(severityOf(remark({ profile: vt(5) }), defaults, true), 'critical');
  assert.equal(severityOf(remark({ status: 'partial', profile: vt(12) }), defaults, true), 'critical');
  assert.equal(severityOf(remark({ profile: vt(4.99) }), defaults, true), 'warning');
  assert.equal(severityOf(remark({}), defaults, false), 'warning');
  assert.equal(severityOf(remark({ status: 'partial' }), defaults, false), 'warning');
});

test('hideColdWarnings only applies with profile data', () => {
  const s = { ...defaults, hideColdWarnings: true };
  assert.equal(severityOf(remark({ profile: vt(1) }), s, true), undefined);
  assert.equal(severityOf(remark({}), s, true), undefined);
  assert.equal(severityOf(remark({}), s, false), 'warning');
  assert.equal(severityOf(remark({ profile: vt(50) }), s, true), 'critical');
});

test('SLP missed is hidden unless enabled', () => {
  const slp = remark({ pass: 'slp-vectorizer' });
  assert.equal(severityOf(slp, defaults, false), undefined);
  assert.equal(severityOf(slp, { ...defaults, showSlpMissed: true }, false), 'warning');
  assert.equal(severityOf(remark({ pass: 'slp-vectorizer', status: 'vectorized' }), defaults, false), 'good');
});

test('worst and summarize', () => {
  assert.equal(worst(['good', undefined, 'critical', 'warning']), 'critical');
  assert.equal(worst([undefined]), undefined);
  const s = summarize(
    [remark({ status: 'vectorized' }), remark({ profile: vt(30) }), remark({ status: 'partial' }), remark({ pass: 'slp-vectorizer' })],
    defaults,
    true,
  );
  assert.deepEqual(s, { vectorized: 1, missed: 1, partial: 1, critical: 1, warning: 1 });
});

test('parseReport validates and drops malformed remarks', () => {
  const r = parseReport(
    JSON.stringify({
      version: 2,
      workspace_root: 'C:/w',
      profile_source: 'perf',
      files: {
        'a.cpp': {
          hash: 'fnv1a32:00000000',
          remarks: [
            { line: 3, status: 'partial', pass: 'loop-vectorize', messages: ['m', 4], profile: { cpu_time_percent: 7, includes_callees: true } },
            { line: 0, status: 'missed' },
            { line: 2, status: 'bogus' },
          ],
        },
        'b.cpp': 'nope',
      },
    }),
  );
  assert.deepEqual(Object.keys(r.files), ['a.cpp']);
  assert.equal(r.files['a.cpp'].remarks.length, 1);
  assert.deepEqual(r.files['a.cpp'].remarks[0].messages, ['m']);
  assert.equal(r.files['a.cpp'].remarks[0].vector_width, null);
  assert.equal(r.files['a.cpp'].remarks[0].profile?.includes_callees, true);
  assert.equal(r.profile_source, 'perf');
  assert.throws(() => parseReport('{"version": 1, "files": {}}'), /newer simd-lens-cli/);
  assert.throws(() => parseReport('{"version": 3, "files": {}}'), /update the SIMD Lens extension/);
});

test('sourceHash matches the CLI (FNV-1a 32, BOM ignored)', () => {
  const enc = new TextEncoder();
  assert.equal(sourceHash(new Uint8Array()), 'fnv1a32:811c9dc5');
  assert.equal(sourceHash(enc.encode('a')), 'fnv1a32:e40c292c');
  assert.equal(sourceHash(enc.encode('foobar')), 'fnv1a32:bf9cf968');
  assert.equal(sourceHash(new Uint8Array([0xef, 0xbb, 0xbf, 0x61])), 'fnv1a32:e40c292c');
});

function change(startLine: number, startCharacter: number, endLine: number, endCharacter: number, text: string): LineChange {
  return { startLine, startCharacter, endLine, endCharacter, text };
}

test('shiftLines follows inserted and deleted lines', () => {
  // Enter at the end of line 2: lines after 2 move down.
  let lines = [1, 2, 5];
  shiftLines(lines, [change(2, 10, 2, 10, '\n')]);
  assert.deepEqual(lines, [1, 2, 6]);

  // Paste two whole lines at column 0 of line 2: line 2 itself moves.
  lines = [1, 2, 5];
  shiftLines(lines, [change(2, 0, 2, 0, 'a\nb\n')]);
  assert.deepEqual(lines, [1, 4, 7]);

  // Delete lines 2-3 (joining into line 1's end): markers inside collapse.
  lines = [1, 2, 3, 6];
  shiftLines(lines, [change(1, 8, 3, 4, '')]);
  assert.deepEqual(lines, [1, 1, 1, 4]);

  // Typing inside a line changes nothing.
  lines = [4];
  shiftLines(lines, [change(4, 3, 4, 3, 'x')]);
  assert.deepEqual(lines, [4]);

  // Multi-cursor: two insertions in one event.
  lines = [0, 3, 6];
  shiftLines(lines, [change(1, 0, 1, 0, '\n'), change(4, 2, 4, 2, '\n\n')]);
  assert.deepEqual(lines, [0, 4, 9]);
});

test('paths mirror the CLI normalizer', () => {
  assert.equal(toHostForm('/mnt/c/code/x.cpp', true), 'C:/code/x.cpp');
  assert.equal(toHostForm('c:\\code\\.\\a\\..\\x.cpp', true), 'C:/code/x.cpp');
  assert.equal(toHostForm('C:/code/x.cpp', false), '/mnt/c/code/x.cpp');
  assert.equal(resolveKey('src/a.cpp', '/mnt/c/repo', true), 'C:/repo/src/a.cpp');
  assert.equal(resolveKey('/usr/include/x.h', '/home/u/r', false), '/usr/include/x.h');
  assert.equal(resolveKey('src/a.cpp', 'C:/repo/', true), 'C:/repo/src/a.cpp');
  assert.equal(lookupKey('C:/Repo/A.cpp', true), 'c:/repo/a.cpp');
  assert.equal(lookupKey('/Repo/A.cpp', false), '/Repo/A.cpp');
});

test('bundled CLI exists for Windows x64 and Linux x64 only', () => {
  assert.equal(bundledTarget('win32', 'x64'), 'win32-x64');
  assert.equal(bundledTarget('linux', 'x64'), 'linux-x64');
  assert.equal(bundledTarget('linux', 'arm64'), undefined);
  assert.equal(bundledTarget('darwin', 'x64'), undefined);
  assert.equal(exeName('win32'), 'simd-lens-cli.exe');
  assert.equal(exeName('linux'), 'simd-lens-cli');
});

test('expandFolderPath expands ${workspaceFolder} and resolves relative paths', () => {
  const root = nodePath.resolve('/repo');
  assert.equal(expandFolderPath('${workspaceFolder}/build', root), nodePath.join(root, 'build'));
  assert.equal(expandFolderPath('out/hot.csv', root), nodePath.join(root, 'out', 'hot.csv'));
  assert.equal(expandFolderPath('  ', root), '');
  const abs = nodePath.resolve('/elsewhere/b');
  assert.equal(expandFolderPath(abs, root), abs);
});

test('cliArgs passes only the profiles that are set', () => {
  assert.deepEqual(cliArgs({ workspace: 'W', buildDir: 'B', output: 'O' }), [
    '--workspace', 'W', '--build-dir', 'B', '--output', 'O', '--clean-yaml',
  ]);
  assert.deepEqual(cliArgs({ workspace: 'W', buildDir: 'B', output: 'O', vtuneCsv: 'h.csv', perfScript: '' }).slice(7), [
    '--vtune-csv', 'h.csv',
  ]);
});

test('record files and outdated output', () => {
  assert.ok(isRecordFile('CMakeFiles/a.dir/a.cpp.opt.yaml'));
  assert.ok(isRecordFile('a.cpp.obj.optrpt'));
  assert.ok(!isRecordFile('simd-lens.json'));
  assert.ok(!isRecordFile('a.yaml'));
  assert.equal(outputOutdated(undefined, undefined), false);
  assert.equal(outputOutdated(undefined, 5), true);
  assert.equal(outputOutdated(10, 5), false);
  assert.equal(outputOutdated(10, 11), true);
});

test('enableSettings adds the module and keeps other settings', () => {
  const mod = 'C:\\Users\\u\\globalStorage\\sbteruru.simd-lens\\simd-lens-records.cmake';
  const value = 'C:/Users/u/globalStorage/sbteruru.simd-lens/simd-lens-records.cmake';
  assert.equal(cmakePath(mod), value);
  assert.deepEqual(enableSettings(undefined, mod), { kind: 'updated', settings: { CMAKE_PROJECT_INCLUDE: value } });
  assert.deepEqual(enableSettings({ FOO: 'ON' }, mod), {
    kind: 'updated',
    settings: { FOO: 'ON', CMAKE_PROJECT_INCLUDE: value },
  });
  assert.deepEqual(enableSettings({ CMAKE_PROJECT_INCLUDE: value }, mod), { kind: 'unchanged' });
  // An older copy of the module (another path) is replaced; someone else's include is not.
  assert.equal(enableSettings({ CMAKE_PROJECT_INCLUDE: '/old/simd-lens-records.cmake' }, mod).kind, 'updated');
  assert.deepEqual(enableSettings({ CMAKE_PROJECT_INCLUDE: '/p/other.cmake' }, mod), {
    kind: 'conflict',
    existing: '/p/other.cmake',
  });
  assert.equal(enableSettings({ CMAKE_PROJECT_INCLUDE: '' }, mod).kind, 'updated');
});

test('disableSettings removes only our module', () => {
  assert.equal(disableSettings(undefined), null);
  assert.equal(disableSettings({ CMAKE_PROJECT_INCLUDE: '/p/other.cmake' }), null);
  assert.equal(disableSettings({ CMAKE_PROJECT_INCLUDE: '/g/simd-lens-records.cmake' }), undefined);
  assert.deepEqual(disableSettings({ FOO: 'ON', CMAKE_PROJECT_INCLUDE: '/g/simd-lens-records.cmake' }), { FOO: 'ON' });
  assert.ok(isOurModule('C:\\g\\simd-lens-records.cmake'));
  assert.ok(!isOurModule('/g/my-simd-lens-records.cmake'));
  assert.equal(commandLineOption('C:\\g\\simd-lens-records.cmake'), '"-DCMAKE_PROJECT_INCLUDE=C:/g/simd-lens-records.cmake"');
});
