import { createHash } from 'node:crypto';
import { mkdirSync, mkdtempSync, readFileSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';
import { runTestsCommand } from '../../src/cli/tests/index.ts';
import { createTestOperations, type DefaultTestOperations } from '../../src/operations/tests.ts';
import { canonicalJson } from '../../src/tests/execution/canonical.ts';
import { ExecutionContractError, type ExecutionPlan, type NodeOutcome } from '../../src/tests/execution/types.ts';
import { testId } from '../../src/tests/registry.ts';
import { JsonlRunStore } from '../../src/tests/run-store.ts';
import type { TestRecord } from '../../src/tests/types.ts';
import { augurConfig, record, runRecord } from './fixtures.ts';

const HEAD = 'a'.repeat(40);
const SUBJECT = { prHeadSha: HEAD, baseSha: 'b'.repeat(40), treeHash: 'c'.repeat(40) };
const POLICY = {
  schema: 'revisor.test-policy/1',
  resources: [{ id: 'test-db', scope: 'service', modes: ['shared', 'exclusive'] }],
  environments: [{ profile: 'node22', os: 'linux', arch: 'x64' }],
  cost: { default: { cpu: 2, ramMb: 1024, gpu: 0, expectedMs: 30_000 }, max: { cpu: 4 } },
};

function commandTest(name: string, overrides: Partial<TestRecord> = {}): TestRecord {
  const file = 'test/example.test.ts';
  return record({
    id: testId('Example/Repo', file, name),
    name,
    file,
    runner: 'command',
    command: ['node', '-e', `process.exit(0) // ${name}`],
    domains: { business: ['billing'], program: ['domain-logic/billing'] },
    ...overrides,
  });
}

interface Harness { root: string; repo: string; store: JsonlRunStore; operations: DefaultTestOperations }

function harness(records: readonly TestRecord[], config: Record<string, unknown> = {}): Harness {
  const root = mkdtempSync(join(tmpdir(), 'augur-exec-plan-'));
  const repo = join(root, 'repo');
  mkdirSync(join(repo, '.augur'), { recursive: true });
  mkdirSync(join(repo, 'test'), { recursive: true });
  writeFileSync(join(repo, 'test', 'example.test.ts'), 'export {};\n', 'utf8');
  writeFileSync(join(repo, '.augur', 'tests.config.json'), JSON.stringify({
    version: 2,
    repository: 'Example/Repo',
    defaultBus: 'local',
    runners: { vitest: { command: ['vitest'] }, command: {} },
    timeoutMs: 5000,
    ...config,
  }), 'utf8');
  writeFileSync(join(repo, '.augur', 'tests.jsonl'), records.map((item) => JSON.stringify(item)).join('\n') + '\n', 'utf8');
  const store = new JsonlRunStore(join(root, 'runs.jsonl'), { retentionDays: 30, maxRunsPerRepository: 200 });
  const operations = createTestOperations({
    config: augurConfig(root, repo),
    store,
    now: () => new Date('2026-08-23T00:05:00.000Z'),
    execPlanDependencies: { headReader: () => HEAD, idFactory: () => 'xp_20260823T000500_0001' },
  });
  return { root, repo, store, operations };
}

/** One recorded run per status, oldest first, so the last entry is the newest sample. */
async function seedHistory(store: JsonlRunStore, id: string, statuses: ReadonlyArray<'passed' | 'failed'>, durationMs = 100): Promise<void> {
  for (const [index, status] of statuses.entries()) {
    const second = String(index).padStart(2, '0');
    await store.put(runRecord({
      runId: `r-202608230000${second}000-${id.slice(2, 10)}`,
      startedAt: `2026-08-23T00:00:${second}.000Z`,
      finishedAt: `2026-08-23T00:00:${second}.500Z`,
      bundle: { kind: 'ids', selector: null, testIds: [id], reason: { [id]: 'explicit' } },
      results: [{ testId: id, status, durationMs }],
      summary: { total: 1, passed: status === 'passed' ? 1 : 0, failed: status === 'failed' ? 1 : 0, skipped: 0, error: 0 },
      status,
    }));
  }
}

function plan(h: Harness, input: Partial<Parameters<DefaultTestOperations['execPlan']>[0]> = {}): Promise<ExecutionPlan> {
  return h.operations.execPlan({ repoPath: h.repo, bundles: ['domain:billing'], subject: SUBJECT, ...input });
}

function sha256(text: string): string {
  return createHash('sha256').update(text, 'utf8').digest('hex');
}

function writeOutcome(directory: string, planValue: ExecutionPlan, nodeId: string, overrides: Partial<NodeOutcome> & { out?: string } = {}): string {
  mkdirSync(directory, { recursive: true });
  const { out = '', ...fields } = overrides;
  writeFileSync(join(directory, `${nodeId}.stdout`), out, 'utf8');
  writeFileSync(join(directory, `${nodeId}.stderr`), '', 'utf8');
  const outcome = {
    schema: 'revisor.node-outcome/1',
    executionPlanId: planValue.executionPlanId,
    planDigest: planValue.planDigest,
    nodeId,
    nodeRunId: `nr_${nodeId}`,
    generation: 1,
    termination: 'exited',
    exitCode: 0,
    startedAt: '2026-08-23T00:06:00.000Z',
    finishedAt: '2026-08-23T00:06:02.000Z',
    treeHashAtStart: SUBJECT.treeHash,
    treeHashAtEnd: SUBJECT.treeHash,
    environment: { os: 'linux', arch: 'x64' },
    stdout: { file: `${nodeId}.stdout`, sha256: sha256(out), size: Buffer.byteLength(out) },
    stderr: { file: `${nodeId}.stderr`, sha256: sha256(''), size: 0 },
    ...fields,
  };
  const path = join(directory, `${nodeId}.json`);
  writeFileSync(path, JSON.stringify(outcome), 'utf8');
  return path;
}

function savePlan(h: Harness, value: ExecutionPlan): string {
  const path = join(h.root, 'plan.json');
  writeFileSync(path, JSON.stringify(value), 'utf8');
  return path;
}

async function contractError(action: Promise<unknown>): Promise<ExecutionContractError> {
  const error = await action.then(() => undefined, (caught: unknown) => caught);
  expect(error).toBeInstanceOf(ExecutionContractError);
  return error as ExecutionContractError;
}

describe('augur tests exec-plan', () => {
  // put() sweeps by the real clock; the fixtures are dated 2026-08-23
  beforeEach(() => {
    vi.useFakeTimers({ toFake: ['Date'] });
    vi.setSystemTime(new Date('2026-08-23T00:05:00.000Z'));
  });
  afterEach(() => {
    vi.useRealTimers();
  });

  it('puts a test selected by two bundles into the plan once and records both bundles', async () => {
    const shared = commandTest('shared', { domains: { business: ['billing', 'http-api'], program: ['domain-logic/billing'] } });
    const only = commandTest('only billing');
    const h = harness([shared, only]);
    const result = await plan(h, { bundles: ['domain:billing', 'domain:http-api'] });
    expect(result.nodes.flatMap((node) => node.testIds).sort()).toEqual([shared.id, only.id].sort());
    expect(result.selectedBy[shared.id]).toEqual(['domain:billing', 'domain:http-api']);
    expect(result.selectedBy[only.id]).toEqual(['domain:billing']);
    expect(result.requiredTestIds).toEqual([shared.id, only.id].sort());
  });

  it('is deterministic: the same inputs give the same nodes, order and digest', async () => {
    const h = harness([commandTest('one'), commandTest('two'), commandTest('three')]);
    const first = await plan(h);
    const second = await plan(h);
    expect(second.planDigest).toBe(first.planDigest);
    expect(canonicalJson(second.nodes)).toBe(canonicalJson(first.nodes));
    expect(first.nodes.map((node) => node.order)).toEqual([0, 1, 2]);
  });

  it('orders the least predictable first and shorter first within a class', async () => {
    const failing = commandTest('failing');
    const unknown = commandTest('unknown');
    const volatile = commandTest('volatile');
    const exposed = commandTest('exposed', { anchors: ['anchor-changed'] });
    const stableSlow = commandTest('stable slow');
    const stableFast = commandTest('stable fast');
    const h = harness([failing, unknown, volatile, exposed, stableSlow, stableFast]);
    await seedHistory(h.store, failing.id, ['passed', 'passed', 'passed', 'failed']);
    await seedHistory(h.store, unknown.id, ['passed', 'passed']);
    await seedHistory(h.store, volatile.id, ['passed', 'failed', 'passed', 'failed', 'passed']);
    await seedHistory(h.store, exposed.id, ['passed', 'passed', 'passed', 'passed']);
    await seedHistory(h.store, stableSlow.id, ['passed', 'passed', 'passed'], 900);
    await seedHistory(h.store, stableFast.id, ['passed', 'passed', 'passed'], 50);
    const result = await plan(h, { baseLedger: [failing, unknown, volatile, exposed, stableSlow, stableFast], baseConfig: baseConfig(), changedAnchors: ['anchor-changed'] });
    const byOrder = result.nodes.map((node) => node.testIds[0]);
    expect(byOrder).toEqual([failing.id, unknown.id, volatile.id, exposed.id, stableFast.id, stableSlow.id]);
    expect(result.nodes.map((node) => node.predictability)).toEqual(['failing', 'unknown', 'volatile', 'exposed', 'stable', 'stable']);
    expect(result.predictability[volatile.id]).toMatchObject({ samples: 5, flips: 4, passRate: 0.6, lastStatus: 'passed' });
    expect(result.predictability[stableFast.id]).toMatchObject({ proximity: 'unrelated', expectedMs: 50 });
    expect(result.nodes.at(-1)!.cost).toMatchObject({ expectedMs: 900, expectedMsSource: 'history' });
  });

  it('keeps setup before, cleanup after, and gives the setup the urgency of what needs it', async () => {
    const setup = commandTest('migrate', { role: 'setup', resources: [{ id: 'test-db', mode: 'exclusive', scope: 'service' }] });
    const body = commandTest('integration', { requires: [setup.id], resources: [{ id: 'test-db', mode: 'exclusive', scope: 'service' }] });
    const cleanup = commandTest('drop', { role: 'cleanup', cleanupOf: setup.id });
    const stable = commandTest('stable');
    const h = harness([setup, body, cleanup, stable]);
    await seedHistory(h.store, stable.id, ['passed', 'passed', 'passed']);
    const result = await plan(h, { policy: POLICY as never, baseLedger: [setup, body, cleanup, stable], baseConfig: baseConfig() });
    const order = (id: string) => result.nodes.find((node) => node.testIds.includes(id))!;
    expect(order(setup.id).order).toBe(0); // body is `unknown` (no history) and outranks the stable test
    expect(order(body.id).order).toBe(1);
    expect(order(stable.id).order).toBe(2);
    expect(order(cleanup.id).order).toBe(3);
    expect(order(body.id).requires).toEqual([order(setup.id).nodeId]);
    expect(order(cleanup.id).cleanupOf).toBe(order(setup.id).nodeId);
    expect(order(cleanup.id).requires).toEqual([]);
    expect(result.requiredTestIds).toEqual([body.id, stable.id].sort());
    expect(result.reason[setup.id]).toBe(`requires:${body.id}`);
    expect(order(body.id).cost).toMatchObject({ cpu: 2, ramMb: 1024, expectedMsSource: 'default' });
  });

  it('marks a changed or new declaration as changed and takes its isolation back to unknown', async () => {
    const kept = commandTest('kept', { isolation: 'declared' });
    const widened = commandTest('widened', { isolation: 'declared', resources: [{ id: 'test-db', mode: 'shared', scope: 'service' }] });
    const added = commandTest('added', { isolation: 'declared' });
    const h = harness([kept, widened, added]);
    const base = [kept, { ...widened, resources: [{ id: 'test-db', mode: 'exclusive', scope: 'service' }] }];
    const result = await plan(h, { baseLedger: base, baseConfig: baseConfig() });
    const node = (id: string) => result.nodes.find((candidate) => candidate.testIds.includes(id))!;
    expect(node(kept.id)).toMatchObject({ declarationChanged: false, isolation: 'declared' });
    expect(node(widened.id)).toMatchObject({ declarationChanged: true, isolation: 'unknown', predictability: 'unknown' });
    expect(node(added.id)).toMatchObject({ declarationChanged: true, isolation: 'unknown' });
    const withoutBase = await plan(h);
    expect(withoutBase.nodes.every((candidate) => candidate.declarationChanged && candidate.isolation === 'unknown')).toBe(true);
  });

  it('reports contract violations with their codes instead of guessing', async () => {
    const a = commandTest('a');
    const b = commandTest('b');
    const cyclic = harness([{ ...a, requires: [b.id] }, { ...b, requires: [a.id] }]);
    expect((await contractError(plan(cyclic))).code).toBe('plan_cycle');

    const missing = harness([{ ...a, requires: ['t-000000000000'] }]);
    expect((await contractError(plan(missing))).code).toBe('plan_unknown_requirement');

    const resource = harness([commandTest('r', { resources: [{ id: 'prod-db', mode: 'exclusive', scope: 'service' }] })]);
    expect((await contractError(plan(resource, { policy: POLICY as never }))).code).toBe('policy_unknown_resource');

    const profile = harness([commandTest('p', { environment: { profile: 'gpu-box' } })]);
    expect((await contractError(plan(profile, { policy: POLICY as never }))).code).toBe('policy_unknown_environment');

    const oldVersion = harness([commandTest('v', { isolation: 'declared' })], { version: 1 });
    expect((await contractError(plan(oldVersion))).code).toBe('ledger_version_unsupported');

    const head = harness([a]);
    expect((await contractError(plan(head, { subject: { ...SUBJECT, prHeadSha: 'd'.repeat(40) } }))).code).toBe('subject_head_mismatch');
    expect((await contractError(plan(head, { planSchema: 2 }))).code).toBe('schema_unsupported');
  });

  it('does not skip a malformed ledger line', async () => {
    const h = harness([commandTest('ok')]);
    writeFileSync(join(h.repo, '.augur', 'tests.jsonl'), `${JSON.stringify(commandTest('ok'))}\n{"id":"t-broken"}\n`, 'utf8');
    const error = await contractError(plan(h));
    expect(error.code).toBe('ledger_invalid');
    expect(JSON.stringify(error.details)).toContain('line 2');
  });

  it('reads a version 1 ledger as an all-serial plan', async () => {
    const h = harness([commandTest('one'), commandTest('two')], { version: 1 });
    const result = await plan(h, { baseLedger: [commandTest('one'), commandTest('two')], baseConfig: baseConfig({ version: 1 }) });
    expect(result.nodes.every((node) => node.isolation === 'unknown' && node.resources.length === 0)).toBe(true);
  });

  it('prints the error as JSON and exits 1 through the CLI, 3 for an empty selection', async () => {
    const h = harness([commandTest('one')]);
    const subject = join(h.root, 'subject.json');
    writeFileSync(subject, JSON.stringify(SUBJECT), 'utf8');
    const run = async (argv: string[]) => {
      let out = '';
      const code = await runTestsCommand(argv, { cwd: h.repo, stdout: (text: string) => { out += text; }, stderr: () => undefined } as never, h.operations);
      return { code, json: JSON.parse(out) as Record<string, unknown> };
    };
    const ok = await run(['exec-plan', '--repo', h.repo, '--bundle', 'domain:billing', '--subject', subject, '--json']);
    expect(ok.code).toBe(0);
    expect(ok.json.schema).toBe('augur.execution-plan/1');
    const empty = await run(['exec-plan', '--repo', h.repo, '--bundle', 'domain:none', '--subject', subject, '--json']);
    expect(empty).toEqual({ code: 3, json: { empty: true, message: 'test bundle is empty' } });
    const unsupported = await run(['exec-plan', '--repo', h.repo, '--bundle', 'domain:billing', '--subject', subject, '--plan-schema', '9', '--json']);
    expect(unsupported.code).toBe(1);
    expect((unsupported.json.error as { code: string }).code).toBe('schema_unsupported');
  });
});

describe('augur tests ingest / seal', () => {
  beforeEach(() => {
    vi.useFakeTimers({ toFake: ['Date'] });
    vi.setSystemTime(new Date('2026-08-23T00:05:00.000Z'));
  });
  afterEach(() => {
    vi.useRealTimers();
  });

  async function twoNodePlan(): Promise<{ h: Harness; value: ExecutionPlan; planPath: string; setup: TestRecord; body: TestRecord; other: TestRecord }> {
    const setup = commandTest('migrate', { role: 'setup' });
    const body = commandTest('integration', { requires: [setup.id] });
    const other = commandTest('unit');
    const h = harness([setup, body, other]);
    const value = await plan(h);
    return { h, value, planPath: savePlan(h, value), setup, body, other };
  }
  const nodeOf = (value: ExecutionPlan, id: string) => value.nodes.find((node) => node.testIds.includes(id))!.nodeId;

  it('derives a result from each way a node can end', async () => {
    const { h, value, planPath, body } = await twoNodePlan();
    const directory = join(h.root, 'outcomes');
    const node = nodeOf(value, body.id);
    const ingest = async (overrides: Parameters<typeof writeOutcome>[3]) => (
      await h.operations.ingest({ planPath, outcomePath: writeOutcome(directory, value, node, overrides) })
    ).results[0]!;
    expect(await ingest({})).toMatchObject({ testId: body.id, status: 'passed', nodeId: node, durationMs: 2000 });
    expect(await ingest({ exitCode: 1 })).toMatchObject({ status: 'failed' });
    expect(await ingest({ termination: 'timed_out', exitCode: null })).toMatchObject({ status: 'error', reason: 'timed_out' });
    expect(await ingest({ termination: 'output_overflow', exitCode: null })).toMatchObject({ status: 'error', reason: 'output_overflow' });
    expect(await ingest({ termination: 'launch_failed', exitCode: null })).toMatchObject({ status: 'error', reason: 'launch_failed' });
    expect(await ingest({ termination: 'cancelled', exitCode: null })).toMatchObject({ status: 'cancelled' });
    expect(await ingest({ termination: 'not_started', exitCode: null, blockedBy: ['n-000000000000'] }))
      .toMatchObject({ status: 'not_run', blockedBy: ['n-000000000000'] });
    expect(await ingest({ termination: 'teleported', exitCode: 0 })).toMatchObject({ status: 'error', reason: 'unknown_termination' });
  });

  it('never passes a node whose tree or environment is not the planned one', async () => {
    const { h, value, planPath, body } = await twoNodePlan();
    const directory = join(h.root, 'outcomes');
    const node = nodeOf(value, body.id);
    const moved = await h.operations.ingest({ planPath, outcomePath: writeOutcome(directory, value, node, { treeHashAtEnd: 'e'.repeat(40) }) });
    expect(moved.results[0]).toMatchObject({ status: 'error', reason: 'tree_changed' });
    const other = await h.operations.ingest({ planPath, outcomePath: writeOutcome(directory, value, node, { treeHashAtStart: 'e'.repeat(40), treeHashAtEnd: 'e'.repeat(40) }) });
    expect(other.results[0]).toMatchObject({ status: 'error', reason: 'tree_changed' });

    const pinned = harness([commandTest('pinned', { environment: { profile: 'node22' } })]);
    const pinnedPlan = await plan(pinned, { policy: POLICY as never });
    const pinnedPath = savePlan(pinned, pinnedPlan);
    const pinnedNode = pinnedPlan.nodes[0]!.nodeId;
    const wrong = await pinned.operations.ingest({
      planPath: pinnedPath,
      outcomePath: writeOutcome(join(pinned.root, 'outcomes'), pinnedPlan, pinnedNode, { environment: { os: 'linux', arch: 'arm64', profile: 'node22' } }),
    });
    expect(wrong.results[0]).toMatchObject({ status: 'error', reason: 'environment_mismatch' });
  });

  it('rejects an outcome of another plan, an unknown node, tampered logs and a tampered plan', async () => {
    const { h, value, planPath, body } = await twoNodePlan();
    const directory = join(h.root, 'outcomes');
    const node = nodeOf(value, body.id);
    const ingest = (path: string, plan = planPath) => contractError(h.operations.ingest({ planPath: plan, outcomePath: path }));
    expect((await ingest(writeOutcome(directory, value, node, { planDigest: 'f'.repeat(64) }))).code).toBe('plan_digest_mismatch');
    expect((await ingest(writeOutcome(directory, value, 'n-ffffffffffff'))).code).toBe('node_unknown');
    const tampered = writeOutcome(directory, value, node);
    writeFileSync(join(directory, `${node}.stdout`), 'rewritten', 'utf8');
    expect((await ingest(tampered)).code).toBe('outcome_invalid');
    const edited = join(h.root, 'edited-plan.json');
    writeFileSync(edited, JSON.stringify({ ...value, requiredTestIds: [] }), 'utf8');
    expect((await ingest(writeOutcome(directory, value, node), edited)).code).toBe('plan_digest_mismatch');
  });

  it('seals passed only when every required test passed, and stores the record', async () => {
    const { h, value, planPath, setup, body, other } = await twoNodePlan();
    const directory = join(h.root, 'outcomes');
    for (const node of value.nodes) writeOutcome(directory, value, node.nodeId);
    const sealed = await h.operations.seal({ planPath, outcomesDirectory: directory, repoPath: h.repo });
    expect(sealed.status).toBe('passed');
    expect(sealed.summary).toMatchObject({ total: 3, passed: 3, notRun: 0, cancelled: 0 });
    expect(sealed.plan).toMatchObject({ planDigest: value.planDigest, generation: 1, subject: SUBJECT, requiredTestIds: [body.id, other.id].sort() });
    expect(sealed.nodes!.map((node) => node.termination)).toEqual(['exited', 'exited', 'exited']);
    expect((await h.store.get(sealed.runId))?.status).toBe('passed');
    expect(sealed.results.map((result) => result.testId).sort()).toEqual([setup.id, body.id, other.id].sort());
  });

  it('seals a missing outcome as not_run and never as passed', async () => {
    const { h, value, planPath, body, other } = await twoNodePlan();
    const directory = join(h.root, 'outcomes');
    for (const node of value.nodes) if (!node.testIds.includes(other.id)) writeOutcome(directory, value, node.nodeId);
    const sealed = await h.operations.seal({ planPath, outcomesDirectory: directory, repoPath: h.repo });
    expect(sealed.status).toBe('error');
    expect(sealed.results.find((result) => result.testId === other.id)).toMatchObject({ status: 'not_run', reason: 'missing_outcome' });
    expect(sealed.results.find((result) => result.testId === body.id)).toMatchObject({ status: 'passed' });
  });

  it('seals failed on a required failure, and blocks dependents of a failed setup', async () => {
    const { h, value, planPath, setup, body, other } = await twoNodePlan();
    const directory = join(h.root, 'outcomes');
    writeOutcome(directory, value, nodeOf(value, setup.id), { exitCode: 2 });
    writeOutcome(directory, value, nodeOf(value, body.id), { termination: 'not_started', exitCode: null, blockedBy: [nodeOf(value, setup.id)] });
    writeOutcome(directory, value, nodeOf(value, other.id), { exitCode: 1 });
    const sealed = await h.operations.seal({ planPath, outcomesDirectory: directory, repoPath: h.repo });
    expect(sealed.status).toBe('failed');
    expect(sealed.results.find((result) => result.testId === body.id)).toMatchObject({ status: 'not_run', blockedBy: [nodeOf(value, setup.id)] });
    expect(sealed.summary).toMatchObject({ failed: 2, notRun: 1 });
  });

  it('refuses duplicate outcomes and outcomes of mixed generations', async () => {
    const { h, value, planPath } = await twoNodePlan();
    const directory = join(h.root, 'outcomes');
    for (const node of value.nodes) writeOutcome(directory, value, node.nodeId);
    const first = value.nodes[0]!.nodeId;
    writeFileSync(join(directory, 'copy.json'), JSON.stringify(readOutcome(directory, first)), 'utf8');
    expect((await contractError(h.operations.seal({ planPath, outcomesDirectory: directory, repoPath: h.repo }))).code).toBe('outcome_duplicate');

    const mixed = join(h.root, 'mixed');
    for (const [index, node] of value.nodes.entries()) writeOutcome(mixed, value, node.nodeId, { generation: index === 0 ? 1 : 2 });
    expect((await contractError(h.operations.seal({ planPath, outcomesDirectory: mixed, repoPath: h.repo }))).code).toBe('outcome_invalid');
  });

  it('feeds sealed results back into predictability', async () => {
    const only = commandTest('learns');
    const h = harness([only]);
    const directory = join(h.root, 'outcomes');
    for (let round = 0; round < 3; round += 1) {
      vi.setSystemTime(new Date(`2026-08-23T00:1${round}:00.000Z`));
      const value = await plan(h, { baseLedger: [only], baseConfig: baseConfig() });
      expect(value.predictability[only.id]!.class).toBe('unknown');
      const out = join(directory, String(round));
      writeOutcome(out, value, value.nodes[0]!.nodeId, { startedAt: `2026-08-23T00:1${round}:01.000Z`, finishedAt: `2026-08-23T00:1${round}:02.000Z` });
      await h.operations.seal({ planPath: savePlan(h, value), outcomesDirectory: out, repoPath: h.repo });
    }
    const learned = await plan(h, { baseLedger: [only], baseConfig: baseConfig() });
    expect(learned.predictability[only.id]).toMatchObject({ class: 'stable', samples: 3, passRate: 1 });
  });
});

function baseConfig(overrides: Record<string, unknown> = {}): Record<string, unknown> {
  return { version: 2, repository: 'Example/Repo', defaultBus: 'local', runners: { vitest: { command: ['vitest'] }, command: {} }, timeoutMs: 5000, ...overrides };
}

function readOutcome(directory: string, nodeId: string): Record<string, unknown> {
  return JSON.parse(readFileSync(join(directory, `${nodeId}.json`), 'utf8')) as Record<string, unknown>;
}

describe('execution declarations outside exec-plan', () => {
  beforeEach(() => {
    vi.useFakeTimers({ toFake: ['Date'] });
    vi.setSystemTime(new Date('2026-08-23T00:05:00.000Z'));
  });
  afterEach(() => {
    vi.useRealTimers();
  });

  it('lint reports broken declarations, and `run` refuses what it cannot order', async () => {
    const setup = commandTest('migrate', { role: 'setup' });
    const body = commandTest('integration', { requires: [setup.id, 't-000000000000'] });
    const stray = commandTest('stray', { role: 'cleanup', cleanupOf: body.id });
    const h = harness([setup, body, stray], { version: 1 });
    const lint = await h.operations.lint({ repoPath: h.repo });
    expect(lint.valid).toBe(false);
    expect(lint.errors.join('\n')).toContain('"version": 2');
    expect(lint.errors.join('\n')).toContain('requires t-000000000000');
    expect(lint.errors.join('\n')).toContain('cleanupOf must name a setup');
    await expect(h.operations.run({ repoPath: h.repo, bundle: 'domain:billing' })).rejects.toThrow(/tests exec-plan/);
  });

  it('a sealed record cannot be flagged as an external verification', async () => {
    const only = commandTest('only');
    const h = harness([only]);
    const value = await plan(h);
    const directory = join(h.root, 'outcomes');
    writeOutcome(directory, value, value.nodes[0]!.nodeId);
    const sealed = await h.operations.seal({ planPath: savePlan(h, value), outcomesDirectory: directory, repoPath: h.repo });
    await h.operations.verdict(sealed.runId, { decision: 'accept', by: 'reviewer', at: '2026-08-23T00:07:00.000Z' });
    await expect(h.operations.flag(sealed.runId, { pullRequestId: 'pr-1' })).rejects.toThrow(/sealed from an execution plan/);
  });
});

describe('ordering tie-breaks', () => {
  it('within a class runs the serial nodes first and keeps equal leases next to each other', async () => {
    const db = (mode: 'shared' | 'exclusive') => [{ id: 'test-db', mode, scope: 'service' as const }];
    const serial = commandTest('serial');
    const free = commandTest('free', { isolation: 'declared' });
    const write = commandTest('write', { isolation: 'declared', resources: db('exclusive') });
    const readA = commandTest('read a', { isolation: 'declared', resources: db('shared') });
    const readB = commandTest('read b', { isolation: 'declared', resources: db('shared') });
    const all = [serial, free, write, readA, readB];
    const h = harness(all);
    const result = await plan(h, { baseLedger: all, baseConfig: baseConfig(), policy: POLICY as never });
    const names = result.nodes.map((node) => result.tests[node.testIds[0]!]!.name);
    expect(names[0]).toBe('serial');
    expect(names[1]).toBe('free');
    expect(names[2]).toBe('write');
    expect(names.slice(3).sort()).toEqual(['read a', 'read b']);
  });
});
