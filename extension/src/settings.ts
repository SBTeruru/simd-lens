import * as vscode from 'vscode';
import type { ProblemsScope, SeveritySettings } from './severity';

export type ProblemsSeverity = 'information' | 'warning' | 'off';

export interface Settings extends SeveritySettings {
  enabled: boolean;
  problemsSeverity: ProblemsSeverity;
  problemsScope: ProblemsScope;
}

export function readSettings(scope?: vscode.ConfigurationScope): Settings {
  const c = vscode.workspace.getConfiguration('simdLens', scope);
  return {
    enabled: c.get<boolean>('enabled', true),
    hotspotThresholdPercent: c.get<number>('hotspotThresholdPercent', 5),
    hideColdWarnings: c.get<boolean>('hideColdWarnings', false),
    showSlpMissed: c.get<boolean>('showSlpMissed', false),
    problemsSeverity: c.get<ProblemsSeverity>('problemsSeverity', 'information'),
    problemsScope: c.get<ProblemsScope>('problemsScope', 'hotAndOpenFiles'),
  };
}
