import { mkdirSync, mkdtempSync, rmSync, utimesSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { describe, expect, it } from 'vitest';
import { runContractsCommand } from '../../src/cli/contracts.ts';
import { main, type CliIo } from '../../src/cli/main.ts';
import { UsageError } from '../../src/cli/args.ts';
import { MAX_LOG_LINE_LENGTH } from '../../src/contracts/log-lines.ts';
import { loadContractTargets } from '../../src/inject/contract-project.ts';
import { runOnProject } from '../../src/inject/project.ts';

const SOURCE = [
  'export function applyPlan(plan, registry) {',
  '  registry.set(plan.id, plan);',
  '  return registry;',
  '}',
  '',
].join('\n');

const PREDICATE = 'export default { post: (result) => result.size > 0 || \'registry shrank\' };\n';

type Capture = { exit: number; stdout: string; stderr: string };

/**
 * A project with one contract wrapped for real: the report only counts events
 * whose marker id the current source carries, so the marker has to come from an
 * actual `apply` rather than from a hand-written id.
 */
async function makeProject(options: { sample?: number; injected?: boolean } = {}): Promise<string> {
  const dir = mkdtempSync(join(tmpdir(), 'augur-contracts-'));
  mkdirSync(join(dir, 'src'), { recursive: true });
  mkdirSync(join(dir, 'contracts'), { recursive: true });
  mkdirSync(join(dir, 'logs'), { recursive: true });
  writeFileSync(join(dir, 'src', 'plan.ts'), SOURCE, 'utf8');
  writeFileSync(join(dir, 'contracts', 'plan.contract.ts'), PREDICATE, 'utf8');
  writeFileSync(join(dir, 'augur.inject.json'), JSON.stringify({ service: 'fixture' }), 'utf8');
  writeFileSync(join(dir, 'augur.contracts.json'), JSON.stringify({
    version: 1,
    contracts: [{
      id: 'C-1',
      criterion: 'C-1 applyPlan(plan, registry): the registry never shrinks',
      symbol: 'applyPlan',
      file: 'src/plan.ts',
      module: 'contracts/plan.contract.ts',
      ...(options.sample === undefined ? {} : { sample: options.sample }),
    }],
  }), 'utf8');

  if (options.injected !== false) {
    const targets = await loadContractTargets(dir, { includeExisting: true });
    runOnProject(dir, 'apply', { write: true, rules: ['contract-wrap'], contractTargets: targets });
  }
  return dir;
}

async function markerIdOf(dir: string): Promise<string> {
  const { activeContractMarkers } = await import('../../src/inject/contract-markers.ts');
  const markers = await activeContractMarkers(dir);
  const id = markers.get('C-1');
  expect(id, 'the fixture must be injected before events are written').toBeDefined();
  return id!;
}

function writeLog(dir: string, lines: readonly unknown[]): void {
  writeFileSync(join(dir, 'logs', 'weaver.jsonl'), `${lines.map((line) => JSON.stringify(line)).join('\n')}\n`, 'utf8');
}

async function report(dir: string, argv: readonly string[]): Promise<Capture> {
  let stdout = '';
  let stderr = '';
  const io: CliIo = { cwd: dir, stdout: (text) => { stdout += text; }, stderr: (text) => { stderr += text; }, readStdin: () => '' };
  // `--logs` is explicit so the developer's own VESTIGIUM_LOGS_DIR cannot feed
  // this fixture; the resolution order itself is covered in project.test.ts.
  const exit = await runContractsCommand(['report', '--project', dir, '--logs', join(dir, 'logs'), ...argv], io);
  return { exit, stdout, stderr };
}

describe('augur contracts report', () => {
  it('requires one of --since or --all', async () => {
    const dir = await makeProject();
    await expect(report(dir, [])).rejects.toThrow(UsageError);
    await expect(report(dir, ['--since', '2026-09-05T00:00:00.000Z', '--all'])).rejects.toThrow(/mutually exclusive/);
  });

  it('refuses --acceptance with --all', async () => {
    const dir = await makeProject();
    await expect(report(dir, ['--all', '--acceptance', '--json'])).rejects.toThrow(/--acceptance cannot be combined with --all/);
  });

  it('rejects a --since that is not an ISO 8601 instant', async () => {
    const dir = await makeProject();
    await expect(report(dir, ['--since', 'yesterday'])).rejects.toThrow(/not an ISO 8601 instant/);
    await expect(report(dir, ['--since', '2026-09-05T00:00:00'])).rejects.toThrow(/not an ISO 8601 instant/);
  });

  it('counts the events the current marker produced and skips foreign ones', async () => {
    const dir = await makeProject();
    const marker = await markerIdOf(dir);
    writeLog(dir, [
      { msg: 'contract observed', ctx: { contract: 'C-1', id: marker, phase: 'ok', observed_at: '2026-09-05T00:00:01.000Z' } },
      { msg: 'contract observed', ctx: { contract: 'C-1', id: 'someone-elses-marker', phase: 'ok', observed_at: '2026-09-05T00:00:02.000Z' } },
    ]);
    const result = await report(dir, ['--since', '2026-09-05T00:00:00.000Z', '--json']);
    const parsed = JSON.parse(result.stdout) as { contracts: Array<{ state: string; calls: number }>; diagnostics: { foreign: number } };
    expect(result.exit).toBe(0);
    expect(parsed.contracts[0]).toMatchObject({ state: 'covered', calls: 1 });
    expect(parsed.diagnostics.foreign).toBe(1);
  });

  it('answers unrecorded, without counts, when the log directory does not exist', async () => {
    const dir = await makeProject();
    rmSync(join(dir, 'logs'), { recursive: true });
    const result = await report(dir, ['--since', '2026-09-05T00:00:00.000Z', '--json']);
    const parsed = JSON.parse(result.stdout) as Record<string, unknown> & { contracts: Array<Record<string, unknown>> };
    expect(result.exit).toBe(0);
    expect(result.stderr).toBe(`warning: contract log directory not found: ${join(dir, 'logs')}\n`);
    expect(parsed).toMatchObject({ totals: null, diagnostics: null });
    expect(parsed.contracts[0]).toMatchObject({ id: 'C-1', state: 'unrecorded' });
    expect(parsed.contracts[0]).not.toHaveProperty('calls');
    expect((await report(dir, ['--all'])).stdout).not.toMatch(/calls|uncovered/);
  });

  it('is unmet but still a report in the acceptance form when nothing was recorded', async () => {
    const dir = await makeProject();
    rmSync(join(dir, 'logs'), { recursive: true });
    const result = await report(dir, ['--since', '2026-09-05T00:00:00.000Z', '--acceptance']);
    expect(result.exit).toBe(0);
    expect(JSON.parse(result.stdout)).toEqual([
      { criterion: expect.any(String), met: false, note: expect.stringMatching(/^unrecorded: /) },
    ]);
    // The note is relayed to other sessions, so it names no local path.
    expect(result.stdout).not.toContain(dir);
    const sampled = await makeProject({ sample: 0.5 });
    rmSync(join(sampled, 'logs'), { recursive: true });
    await expect(report(sampled, ['--since', '2026-09-05T00:00:00.000Z', '--acceptance'])).rejects.toThrow('sampled: C-1');
  });

  it('does not open a log last written before the window', async () => {
    const dir = await makeProject();
    const marker = await markerIdOf(dir);
    const since = '2026-09-05T00:00:00.000Z';
    writeLog(dir, [{ msg: 'contract observed', ctx: { contract: 'C-1', id: marker, phase: 'ok', observed_at: '2026-09-05T00:00:02.000Z' } }]);
    // One unreadable line would fail the report if this file were opened.
    const old = join(dir, 'logs', 'old.jsonl');
    writeFileSync(old, 'x'.repeat(MAX_LOG_LINE_LENGTH + 1));
    const write = (iso: string): void => utimesSync(old, new Date(iso), new Date(iso));

    write('2026-09-04T23:58:59.000Z');
    expect(JSON.parse((await report(dir, ['--since', since, '--json'])).stdout)).toMatchObject({ totals: { covered: 1 }, diagnostics: { events: 1 } });
    await expect(report(dir, ['--all'])).rejects.toThrow('contract log line exceeds');
    write('2026-09-04T23:59:30.000Z');
    await expect(report(dir, ['--since', since])).rejects.toThrow('contract log line exceeds');
  });

  it('reads only the active log: rotated archives and contracts outside the ledger are not evidence', async () => {
    const dir = await makeProject();
    const marker = await markerIdOf(dir);
    // What the runtime template's daily rotation leaves behind (SPEC-CONTRACT-RUNTIME-TEMPLATE).
    mkdirSync(join(dir, 'logs', 'archive'), { recursive: true });
    writeFileSync(join(dir, 'logs', 'archive', 'contracts-2026-09-04.jsonl'), `${JSON.stringify(
      { msg: 'contract violated', ctx: { contract: 'C-1', id: marker, phase: 'post', reason: 'old', observed_at: '2026-09-05T00:00:01.000Z' } },
    )}\n`, 'utf8');
    writeLog(dir, [
      { msg: 'contract observed', ctx: { contract: 'C-1', id: marker, phase: 'ok', observed_at: '2026-09-05T00:00:02.000Z' } },
      { msg: 'contract violated', ctx: { contract: 'C-9', id: marker, phase: 'post', reason: 'retired', observed_at: '2026-09-05T00:00:03.000Z' } },
    ]);
    const result = await report(dir, ['--since', '2026-09-05T00:00:00.000Z', '--json']);
    const parsed = JSON.parse(result.stdout) as {
      contracts: Array<{ id: string; state: string; calls: number; violationTotal: number }>;
      diagnostics: { events: number; matched: number };
    };
    expect(parsed.contracts).toHaveLength(1);
    expect(parsed.contracts[0]).toMatchObject({ id: 'C-1', state: 'covered', calls: 1, violationTotal: 0 });
    expect(parsed.diagnostics).toMatchObject({ events: 2, matched: 1 });
  });

  it('prints one line per contract for a human', async () => {
    const dir = await makeProject();
    const marker = await markerIdOf(dir);
    writeLog(dir, [
      { msg: 'contract violated', ctx: { contract: 'C-1', id: marker, phase: 'post', reason: 'registry shrank', where: 'src/plan.ts:2', observed_at: '2026-09-05T00:00:01.000Z' } },
    ]);
    const result = await report(dir, ['--since', '2026-09-05T00:00:00.000Z']);
    const [line] = result.stdout.split('\n');
    expect(line).toMatch(/^violated\s+C-1\s+applyPlan\s+calls 1\s+violations 1/);
    expect(line).toContain('registry shrank');
  });

  it('reports not-injected when the source carries no marker', async () => {
    const dir = await makeProject({ injected: false });
    writeLog(dir, [{ msg: 'contract observed', ctx: { contract: 'C-1', id: 'anything', observed_at: '2026-09-05T00:00:01.000Z' } }]);
    const result = await report(dir, ['--all', '--json']);
    const parsed = JSON.parse(result.stdout) as { contracts: Array<{ uncoveredReason: string }> };
    expect(parsed.contracts[0]?.uncoveredReason).toBe('not-injected');
  });

  it('emits the acceptance shape and warns about undated events', async () => {
    const dir = await makeProject();
    const marker = await markerIdOf(dir);
    writeLog(dir, [
      { msg: 'contract observed', ctx: { contract: 'C-1', id: marker, observed_at: '2026-09-05T00:00:01.000Z' } },
      { msg: 'contract observed', ctx: { contract: 'C-1', id: marker } },
    ]);
    const result = await report(dir, ['--since', '2026-09-05T00:00:00.000Z', '--acceptance', '--json']);
    const parsed = JSON.parse(result.stdout) as Array<{ criterion: string; met: boolean; note: string }>;
    expect(parsed).toHaveLength(1);
    expect(parsed[0]).toMatchObject({ criterion: 'C-1 applyPlan(plan, registry): the registry never shrinks', met: true });
    expect(result.stderr).toContain('no readable timestamp');
  });

  it('fails --acceptance when a contract is sampled', async () => {
    const dir = await makeProject({ sample: 0.5 });
    writeLog(dir, []);
    let stderr = '';
    const io: CliIo = {
      cwd: dir,
      stdout: () => {},
      stderr: (text) => { stderr += text; },
      readStdin: () => '',
    };
    const exit = await main([
      'contracts', 'report', '--project', dir, '--logs', join(dir, 'logs'),
      '--since', '2026-09-05T00:00:00.000Z', '--acceptance', '--json',
    ], io);
    expect(exit).toBe(1);
    expect(stderr).toContain('sample 1');
  });

  it('rejects an unknown verb and a project with no contract file', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'augur-empty-'));
    const io: CliIo = { cwd: dir, stdout: () => {}, stderr: () => {}, readStdin: () => '' };
    await expect(runContractsCommand(['summarise'], io)).rejects.toThrow(/unknown contracts verb/);
    await expect(runContractsCommand(['report', '--project', dir, '--all'], io)).rejects.toThrow(/augur\.contracts\.json not found/);
  });
});
