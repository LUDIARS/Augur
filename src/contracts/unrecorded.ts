// What `augur contracts report` answers when the log directory does not exist.
//
// Without a record nobody can say whether a contract was called, so this is a
// state of its own and carries no counts: a zero would read as "never called".
// In the acceptance form it is not `met`. A delegate that reports the criterion
// as unmet or unmeasured still agrees with it; only a claim that it was met is
// left without evidence.

import { assertFullSampling, type AcceptanceItem } from './acceptance.ts';
import type { ContractWindow } from './aggregate.ts';
import type { ContractEntry } from './manifest.ts';
import { normalizeRepoPath } from './paths.ts';

export type UnrecordedReport = {
  readonly window: { readonly since: string | null; readonly until: string | null };
  readonly totals: null;
  readonly diagnostics: null;
  readonly contracts: ReadonlyArray<Pick<ContractEntry, 'id' | 'criterion' | 'symbol' | 'file' | 'sample'> & {
    readonly markerId: string | null;
    readonly state: 'unrecorded';
  }>;
};

const NOTE = 'unrecorded: the contract log directory does not exist, so nothing was counted';

export function unrecordedReport(
  contracts: readonly ContractEntry[],
  activeMarkers: ReadonlyMap<string, string>,
  window: ContractWindow,
): UnrecordedReport {
  return {
    window: { since: window.since ?? null, until: window.until ?? null },
    totals: null,
    diagnostics: null,
    contracts: contracts.map(({ id, criterion, symbol, file, sample }) => ({
      id, criterion, symbol, file: normalizeRepoPath(file), sample, markerId: activeMarkers.get(id) ?? null, state: 'unrecorded',
    })),
  };
}

export function unrecordedAcceptance(report: UnrecordedReport): AcceptanceItem[] {
  assertFullSampling(report.contracts);
  return report.contracts.map(({ criterion }) => ({ criterion, met: false, note: NOTE }));
}

export function formatUnrecordedText(report: UnrecordedReport): string {
  const lines = report.contracts.map((entry) => `unrecorded ${entry.id.padEnd(6)} ${entry.symbol.padEnd(20)} ${entry.file}`);
  return `${[...lines, `summary: ${NOTE}`].join('\n')}\n`;
}

export function formatUnrecordedMarkdown(report: UnrecordedReport): string {
  const lines = report.contracts.map((entry) => `| unrecorded | \`${entry.id}\` | \`${entry.symbol}\` | ${entry.file} |`);
  return `${[
    '## Contracts', '', '| state | id | symbol | file |', '| --- | --- | --- | --- |', ...lines, '', `summary: ${NOTE}`,
  ].join('\n')}\n`;
}
