// `augur tests exec-plan`: turns bundles into an execution plan Revisor launches.
// Augur decides what runs and in which order; it launches nothing here.
// spec/interface/execution-plan.md §3 (plan), §4 (launch), §5 (predictability and ordering), §7 (policy).
import { randomBytes } from 'node:crypto';
import { resolve } from 'node:path';
import { ESSENTIAL_ENV } from '../../bus/index.ts';
import { expandWrapper } from '../../bus/wrapper.ts';
import { resolveBusConfig, type AugurConfig } from '../../config/config.ts';
import { analyzePr, type PrImpact } from '../anatomia.ts';
import { parseBundle, selectBundle } from '../bundle.ts';
import { loadTestsConfig, testsConfigSchema, type BusConfig, type TestsConfig } from '../config.ts';
import { readGitMetadata } from '../git.ts';
import { loadValidatedRegistry, RegistryValidationError } from '../registry.ts';
import { EmptyBundleError } from '../run.ts';
import type { RunStore } from '../run-store.ts';
import { getRunner } from '../runners/index.ts';
import { EXECUTION_DECLARATION_FIELDS, type RunSubject, type TestRecord, type TestResource } from '../types.ts';
import { canonicalJson, digestOf } from './canonical.ts';
import { assessPredictability, classRank, collectHistory, earliestClass } from './predictability.ts';
import {
  EXECUTION_PLAN_SCHEMA,
  ExecutionContractError,
  executionPlanSchema,
  ORDERING_POLICY,
  type ExecutionPlan,
  type PlanNode,
  type TestPolicy,
  type TestPredictability,
} from './types.ts';

export interface ExecPlanInput {
  repoPath: string;
  bundles: readonly string[];
  subject: RunSubject;
  policy?: TestPolicy | undefined;
  /** Parsed lines of the base revision's `.augur/tests.jsonl`. Absent: every declaration counts as changed. */
  baseLedger?: readonly unknown[] | undefined;
  /** Parsed base revision's `.augur/tests.config.json`. */
  baseConfig?: unknown;
  changedAnchors?: readonly string[] | undefined;
  changedPaths?: readonly string[] | undefined;
  /** Bus for tests without a `bus:<name>` tag; defaults to the repository's `defaultBus`. */
  bus?: string | undefined;
  planSchema?: number | undefined;
}

export interface ExecPlanDependencies {
  config: AugurConfig;
  store: RunStore;
  now?: () => Date;
  prAnalyzer?: (repoPath: string, base: string | undefined, depth: number) => Promise<PrImpact>;
  headReader?: (repoPath: string) => string;
  idFactory?: (now: Date) => string;
}

type Role = 'test' | 'setup' | 'cleanup';
const roleOf = (record: TestRecord): Role => record.role ?? 'test';

export async function buildExecutionPlan(input: ExecPlanInput, dependencies: ExecPlanDependencies): Promise<ExecutionPlan> {
  if (input.planSchema !== undefined && input.planSchema !== 1) {
    throw new ExecutionContractError('schema_unsupported', `execution plan schema ${input.planSchema} is not available`, { supported: [1] });
  }
  if (input.bundles.length === 0) throw new ExecutionContractError('ledger_invalid', 'at least one --bundle is required');
  const repoPath = resolve(input.repoPath);
  const testsConfig = ledgerStep(() => loadTestsConfig(repoPath));
  const registry = loadLedger(repoPath);
  requireLedgerVersion(registry, testsConfig);

  const head = (dependencies.headReader ?? ((path: string) => readGitMetadata(path).headSha))(repoPath);
  if (head.toLowerCase() !== input.subject.prHeadSha.toLowerCase()) {
    throw new ExecutionContractError('subject_head_mismatch', `worktree HEAD ${head} is not subject.prHeadSha ${input.subject.prHeadSha}`, {
      expected: input.subject.prHeadSha,
      actual: head,
    });
  }

  // 1. Selection: the union of the bundles, each test once.
  const byId = new Map(registry.map((record) => [record.id, record]));
  const selectedBy = new Map<string, string[]>();
  const reason = new Map<string, string>();
  let analyzedAnchors: string[] | undefined;
  for (const bundle of input.bundles) {
    const parsed = ledgerStep(() => parseBundle(bundle));
    let changedAnchors: string[] = [];
    let impactedAnchors: string[] = [];
    if (parsed.kind === 'pr') {
      const impact = await (dependencies.prAnalyzer ?? analyzePr)(repoPath, parsed.selector ?? undefined, testsConfig.impact.callerDepth);
      changedAnchors = impact.changedAnchors;
      impactedAnchors = impact.impactedAnchors;
      analyzedAnchors = [...(analyzedAnchors ?? []), ...changedAnchors];
    }
    const selection = selectBundle(registry, { ...parsed, changedAnchors, impactedAnchors });
    for (const test of selection.tests) {
      if (roleOf(test) !== 'test') continue; // setup / cleanup enter through `requires` and `cleanupOf` only
      selectedBy.set(test.id, [...(selectedBy.get(test.id) ?? []), bundle]);
      if (!reason.has(test.id)) reason.set(test.id, selection.reason[test.id] ?? bundle);
    }
  }
  if (selectedBy.size === 0) throw new EmptyBundleError(false);

  // 2. Closure over `requires`, then the cleanups of every setup that is in.
  const included = new Map<string, TestRecord>();
  const visit = (id: string, dependent: string | undefined, trail: readonly string[]): void => {
    if (trail.includes(id)) {
      throw new ExecutionContractError('plan_cycle', `requires form a cycle: ${[...trail.slice(trail.indexOf(id)), id].join(' -> ')}`, {
        cycle: [...trail.slice(trail.indexOf(id)), id],
      });
    }
    const record = byId.get(id);
    if (record === undefined || record.status === 'retired') {
      throw new ExecutionContractError('plan_unknown_requirement', `${dependent ?? id} requires ${id}, which is ${record === undefined ? 'not registered' : 'retired'}`, {
        testId: dependent ?? id,
        requires: id,
      });
    }
    if (roleOf(record) === 'cleanup' && dependent !== undefined) {
      throw new ExecutionContractError('plan_invalid_role', `${dependent} requires ${id}, which is a cleanup`, { testId: dependent, requires: id });
    }
    if (!included.has(id)) {
      included.set(id, record);
      if (dependent !== undefined && !reason.has(id)) reason.set(id, `requires:${dependent}`);
    }
    for (const required of record.requires ?? []) visit(required, id, [...trail, id]);
  };
  for (const id of [...selectedBy.keys()].sort()) visit(id, undefined, []);
  for (const record of registry) {
    if (roleOf(record) !== 'cleanup' || record.status === 'retired') continue;
    const setup = record.cleanupOf === undefined ? undefined : byId.get(record.cleanupOf);
    if (record.cleanupOf === undefined || setup === undefined || roleOf(setup) !== 'setup') {
      if (record.cleanupOf !== undefined && included.has(record.cleanupOf)) {
        throw new ExecutionContractError('plan_invalid_role', `${record.id} is a cleanup of ${record.cleanupOf}, which is not a setup`, { testId: record.id });
      }
      continue;
    }
    if (!included.has(setup.id)) continue;
    if ((record.requires ?? []).length > 0) {
      throw new ExecutionContractError('plan_invalid_role', `${record.id} is a cleanup and must not declare requires`, { testId: record.id });
    }
    included.set(record.id, record);
    reason.set(record.id, `cleanup-of:${setup.id}`);
  }
  for (const record of included.values()) {
    if (roleOf(record) !== 'cleanup' && record.cleanupOf !== undefined) {
      throw new ExecutionContractError('plan_invalid_role', `${record.id} declares cleanupOf but its role is ${roleOf(record)}`, { testId: record.id });
    }
  }
  const records = [...included.values()].sort((left, right) => left.id.localeCompare(right.id));

  // 3. Host policy, buses, declaration changes.
  const busOf = (record: TestRecord): string => taggedBus(record) ?? input.bus ?? testsConfig.defaultBus;
  const busConfigs = new Map<string, BusConfig>();
  for (const record of records) {
    const name = busOf(record);
    if (!busConfigs.has(name)) busConfigs.set(name, ledgerStep(() => resolveBusConfig(dependencies.config, name, testsConfig.buses)));
    checkPolicy(record, input.policy);
  }
  const changed = declarationChanges(records, testsConfig, busOf, input.baseLedger, input.baseConfig);

  // 4. Predictability from the run history.
  const runs = await dependencies.store.list({ repository: testsConfig.repository });
  const history = collectHistory(runs, new Set(records.map((record) => record.id)));
  const anchorSource = input.changedAnchors ?? analyzedAnchors;
  const changedAnchors = anchorSource === undefined ? undefined : new Set(anchorSource);
  const changedPaths = input.changedPaths === undefined ? undefined : new Set(input.changedPaths.map(posixPath));
  const predictability = new Map<string, TestPredictability>();
  for (const record of records) {
    predictability.set(record.id, assessPredictability(record, history.get(record.id) ?? [], {
      declarationChanged: changed.has(record.id),
      changedAnchors,
      changedPaths,
    }));
  }

  // 5. Nodes: one per process launch.
  const isolationOf = (record: TestRecord): 'declared' | 'unknown' => (
    record.isolation === 'declared' && !changed.has(record.id) ? 'declared' : 'unknown'
  );
  const groups = new Map<string, TestRecord[]>();
  for (const record of records) {
    const bundled = roleOf(record) === 'test' && record.runner === 'vitest' && record.selector === undefined;
    const key = canonicalJson({
      role: roleOf(record),
      runner: record.runner,
      bus: busOf(record),
      requires: [...(record.requires ?? [])].sort(),
      cleanupOf: record.cleanupOf,
      resources: normalizedResources([record]),
      isolation: isolationOf(record),
      environment: record.environment,
      changed: changed.has(record.id),
      single: bundled ? '' : record.id,
    });
    groups.set(key, [...(groups.get(key) ?? []), record]);
  }
  const drafts: Array<Omit<PlanNode, 'order' | 'requires' | 'cleanupOf'> & { records: TestRecord[] }> = [];
  for (const key of [...groups.keys()].sort()) {
    const group = groups.get(key)!;
    const first = group[0]!;
    const busName = busOf(first);
    const busConfig = busConfigs.get(busName)!;
    const invocations = ledgerStep(() => getRunner(first.runner).buildInvocations(group, testsConfig.runners[first.runner] ?? {}));
    for (const invocation of invocations) {
      const tests = [...invocation.tests].sort((left, right) => left.id.localeCompare(right.id));
      const testIds = tests.map((test) => test.id);
      drafts.push({
        records: tests,
        nodeId: `n-${digestOf({ role: roleOf(first), testIds }).slice(0, 12)}`,
        role: roleOf(first),
        runner: first.runner,
        bus: busName,
        testIds,
        resources: normalizedResources(tests),
        isolation: tests.every((test) => isolationOf(test) === 'declared') ? 'declared' : 'unknown',
        declarationChanged: tests.some((test) => changed.has(test.id)),
        predictability: earliestClass(tests.map((test) => predictability.get(test.id)!.class)),
        environment: nodeEnvironment(first, input.policy),
        cost: nodeCost(tests, predictability, input.policy),
        launch: {
          argv: busConfig.type === 'wrapper' ? expandWrapper(busConfig.command, { argv: invocation.argv, cwd: repoPath }) : [...invocation.argv],
          cwd: '.',
          envAllow: [...new Set([...ESSENTIAL_ENV, ...busConfig.env])].filter((name) => !name.startsWith('AUGUR_')).sort(),
          timeoutMs: testsConfig.timeoutMs,
          stop: { mode: 'kill-tree' },
        },
      });
    }
  }

  // 6. Dependencies between nodes, then the start order.
  const nodeOfTest = new Map<string, string>();
  for (const draft of drafts) for (const id of draft.testIds) nodeOfTest.set(id, draft.nodeId);
  const requires = new Map<string, string[]>();
  const cleanupOf = new Map<string, string>();
  for (const draft of drafts) {
    const prerequisites = new Set<string>();
    for (const record of draft.records) {
      for (const required of record.requires ?? []) {
        const node = nodeOfTest.get(required)!;
        if (node !== draft.nodeId) prerequisites.add(node);
      }
    }
    requires.set(draft.nodeId, [...prerequisites].sort());
    const setup = draft.records[0]!.cleanupOf;
    if (draft.role === 'cleanup' && setup !== undefined) cleanupOf.set(draft.nodeId, nodeOfTest.get(setup)!);
  }
  const order = startOrder(drafts, requires, cleanupOf);

  const nodes: PlanNode[] = drafts.map((draft) => {
    const { records: _records, ...node } = draft;
    void _records;
    return {
      ...node,
      order: order.get(draft.nodeId)!,
      requires: requires.get(draft.nodeId)!,
      ...(cleanupOf.has(draft.nodeId) ? { cleanupOf: cleanupOf.get(draft.nodeId)! } : {}),
    };
  }).sort((left, right) => left.order - right.order);

  const usedRunners = [...new Set(records.map((record) => record.runner))].sort();
  const body = {
    schema: EXECUTION_PLAN_SCHEMA,
    repository: testsConfig.repository,
    subject: input.subject,
    definitionDigest: digestOf({
      records: records.map(definitionOf),
      runners: Object.fromEntries(usedRunners.map((runner) => [runner, testsConfig.runners[runner] ?? {}])),
      buses: Object.fromEntries([...busConfigs.entries()].sort(([left], [right]) => left.localeCompare(right))),
      timeoutMs: testsConfig.timeoutMs,
    }),
    bundles: [...input.bundles],
    requiredTestIds: records.filter((record) => roleOf(record) === 'test').map((record) => record.id),
    selectedBy: Object.fromEntries(records.map((record) => [record.id, selectedBy.get(record.id) ?? []])),
    reason: Object.fromEntries(records.map((record) => [record.id, reason.get(record.id) ?? ''])),
    ordering: { policy: ORDERING_POLICY },
    tests: Object.fromEntries(records.map((record) => [record.id, {
      name: record.name,
      file: record.file,
      ...(record.selector === undefined ? {} : { selector: record.selector }),
      role: roleOf(record),
    }])),
    predictability: Object.fromEntries(records.map((record) => [record.id, predictability.get(record.id)!])),
    nodes,
  } satisfies Omit<ExecutionPlan, 'executionPlanId' | 'createdAt' | 'planDigest'>;
  const now = (dependencies.now ?? (() => new Date()))();
  return executionPlanSchema.parse({
    ...body,
    executionPlanId: (dependencies.idFactory ?? createExecutionPlanId)(now),
    createdAt: now.toISOString(),
    planDigest: planDigestOf(body),
  });
}

/** The digest covers everything but the plan's identity (`executionPlanId`, `createdAt`) and the digest itself. */
export function planDigestOf(plan: Record<string, unknown>): string {
  const { executionPlanId: _id, createdAt: _createdAt, planDigest: _digest, ...body } = plan;
  void _id; void _createdAt; void _digest;
  return digestOf(body);
}

export function createExecutionPlanId(now = new Date()): string {
  const timestamp = now.toISOString().replace(/[-:]/g, '').replace(/\.\d+Z$/, '');
  return `xp_${timestamp}_${randomBytes(2).toString('hex')}`;
}

/** Same rule Revisor used for its own bus planning: the first well-formed `bus:<name>` tag. */
export function taggedBus(record: TestRecord): string | undefined {
  for (const tag of record.tags ?? []) {
    if (!tag.startsWith('bus:')) continue;
    const name = tag.slice(4);
    if (/^[A-Za-z0-9_.-]{1,64}$/.test(name)) return name;
  }
  return undefined;
}

function loadLedger(repoPath: string): TestRecord[] {
  try {
    return loadValidatedRegistry(repoPath);
  } catch (error) {
    if (error instanceof RegistryValidationError) {
      const duplicate = error.errors.some((message) => message.includes('duplicate id'));
      throw new ExecutionContractError(duplicate ? 'plan_duplicate_id' : 'ledger_invalid', error.message, { errors: error.errors });
    }
    throw error;
  }
}

/** Ledger and configuration faults are the caller's to fix (exit 1), not internal errors. */
function ledgerStep<T>(step: () => T): T {
  try {
    return step();
  } catch (error) {
    if (error instanceof ExecutionContractError) throw error;
    throw new ExecutionContractError('ledger_invalid', error instanceof Error ? error.message : String(error));
  }
}

function requireLedgerVersion(registry: readonly TestRecord[], config: TestsConfig): void {
  if (config.version >= 2) return;
  const declaring = registry.filter((record) => EXECUTION_DECLARATION_FIELDS.some((field) => record[field] !== undefined));
  if (declaring.length === 0) return;
  throw new ExecutionContractError(
    'ledger_version_unsupported',
    'execution declarations need "version": 2 in .augur/tests.config.json',
    { testIds: declaring.map((record) => record.id) },
  );
}

function checkPolicy(record: TestRecord, policy: TestPolicy | undefined): void {
  if (policy === undefined) return;
  for (const resource of record.resources ?? []) {
    const known = policy.resources.find((candidate) => candidate.id === resource.id);
    if (known === undefined || known.scope !== resource.scope || !known.modes.includes(resource.mode)) {
      throw new ExecutionContractError('policy_unknown_resource', `${record.id}: resource ${resource.id} (${resource.mode}, ${resource.scope}) is not in the host policy`, {
        testId: record.id,
        resource,
      });
    }
  }
  const profile = record.environment?.profile;
  if (profile !== undefined && !policy.environments.some((candidate) => candidate.profile === profile)) {
    throw new ExecutionContractError('policy_unknown_environment', `${record.id}: environment profile ${profile} is not in the host policy`, {
      testId: record.id,
      profile,
    });
  }
}

/** Records whose execution declaration differs from the base revision, or that the base does not have. */
function declarationChanges(
  records: readonly TestRecord[],
  config: TestsConfig,
  busOf: (record: TestRecord) => string,
  baseLedger: readonly unknown[] | undefined,
  baseConfigRaw: unknown,
): Set<string> {
  const all = new Set(records.map((record) => record.id));
  if (baseLedger === undefined) return all;
  const baseConfig = baseConfigRaw === undefined ? undefined : testsConfigSchema.safeParse(baseConfigRaw);
  if (baseConfig === undefined || !baseConfig.success || baseConfig.data.timeoutMs !== config.timeoutMs) return all;
  const base = new Map<string, Record<string, unknown>>();
  for (const line of baseLedger) {
    if (line !== null && typeof line === 'object' && typeof (line as { id?: unknown }).id === 'string') {
      base.set((line as { id: string }).id, line as Record<string, unknown>);
    }
  }
  const declaration = (record: Record<string, unknown>, bus: string): string => canonicalJson({
    role: record.role ?? 'test',
    requires: Array.isArray(record.requires) ? [...record.requires].sort() : [],
    cleanupOf: record.cleanupOf,
    resources: record.resources ?? [],
    isolation: record.isolation ?? 'unknown',
    environment: record.environment,
    cost: record.cost,
    runner: record.runner,
    command: record.command,
    selector: record.selector,
    bus,
  });
  const baseBusOf = (record: Record<string, unknown>): string => {
    const tags = Array.isArray(record.tags) ? record.tags.filter((tag): tag is string => typeof tag === 'string') : [];
    return taggedBus({ tags } as TestRecord) ?? baseConfig.data.defaultBus;
  };
  const changed = new Set<string>();
  for (const record of records) {
    const before = base.get(record.id);
    const bus = busOf(record);
    if (
      before === undefined
      || declaration(before, baseBusOf(before)) !== declaration(record as unknown as Record<string, unknown>, bus)
      || canonicalJson(baseConfig.data.runners[record.runner] ?? {}) !== canonicalJson(config.runners[record.runner] ?? {})
      || canonicalJson(baseConfig.data.buses[bus] ?? null) !== canonicalJson(config.buses[bus] ?? null)
    ) changed.add(record.id);
  }
  return changed;
}

function normalizedResources(tests: readonly TestRecord[]): TestResource[] {
  const merged = new Map<string, TestResource>();
  for (const test of tests) {
    for (const resource of test.resources ?? []) {
      const prior = merged.get(resource.id);
      merged.set(resource.id, prior !== undefined && prior.mode === 'exclusive' ? prior : { ...resource });
    }
  }
  return [...merged.values()].sort((left, right) => left.id.localeCompare(right.id));
}

function nodeEnvironment(record: TestRecord, policy: TestPolicy | undefined): PlanNode['environment'] {
  const declared = record.environment ?? {};
  const host = declared.profile === undefined ? undefined : policy?.environments.find((candidate) => candidate.profile === declared.profile);
  const os = declared.os ?? host?.os;
  const arch = declared.arch ?? host?.arch;
  return {
    ...(declared.profile === undefined ? {} : { profile: declared.profile }),
    ...(os === undefined ? {} : { os }),
    ...(arch === undefined ? {} : { arch }),
    // Cloud placement is not a gate in v1; every node runs on the review host.
    cloud: false,
  };
}

function nodeCost(
  tests: readonly TestRecord[],
  predictability: ReadonlyMap<string, TestPredictability>,
  policy: TestPolicy | undefined,
): PlanNode['cost'] {
  const fallback = policy?.cost.default ?? { cpu: 1, ramMb: 0, gpu: 0, expectedMs: 60_000 };
  const cap = (value: number, limit: number | undefined): number => (limit === undefined ? value : Math.min(value, limit));
  const sources = tests.map((test) => {
    const measured = predictability.get(test.id)?.expectedMs;
    if (measured !== null && measured !== undefined) return { ms: measured, source: 'history' as const };
    if (test.cost?.expectedMs !== undefined) return { ms: test.cost.expectedMs, source: 'declared' as const };
    return { ms: fallback.expectedMs, source: 'default' as const };
  });
  return {
    cpu: cap(Math.max(...tests.map((test) => test.cost?.cpu ?? fallback.cpu)), policy?.cost.max.cpu),
    ramMb: cap(Math.max(...tests.map((test) => test.cost?.ramMb ?? fallback.ramMb)), policy?.cost.max.ramMb),
    gpu: cap(Math.max(...tests.map((test) => test.cost?.gpu ?? fallback.gpu)), policy?.cost.max.gpu),
    expectedMs: sources.reduce((total, item) => total + item.ms, 0),
    expectedMsSource: sources.some((item) => item.source === 'default')
      ? 'default'
      : sources.some((item) => item.source === 'declared') ? 'declared' : 'history',
  };
}

interface OrderDraft {
  nodeId: string;
  role: Role;
  predictability: PlanNode['predictability'];
  isolation: PlanNode['isolation'];
  resources: PlanNode['resources'];
  cost: { expectedMs: number };
}

/**
 * Least predictable first, shorter first within a class; a prerequisite takes the most urgent key of
 * what depends on it, and a cleanup follows everything that depends on its setup.
 */
function startOrder(
  drafts: readonly OrderDraft[],
  requires: ReadonlyMap<string, readonly string[]>,
  cleanupOf: ReadonlyMap<string, string>,
): Map<string, number> {
  const dependents = new Map<string, string[]>(drafts.map((draft) => [draft.nodeId, []]));
  for (const [node, prerequisites] of requires) for (const prerequisite of prerequisites) dependents.get(prerequisite)!.push(node);
  const transitiveDependents = (node: string): string[] => {
    const seen = new Set<string>();
    const stack = [...dependents.get(node)!];
    while (stack.length > 0) {
      const current = stack.pop()!;
      if (seen.has(current)) continue;
      seen.add(current);
      stack.push(...dependents.get(current)!);
    }
    return [...seen];
  };

  // (class, serial before parallel, shorter first, same leases together, id). Running the nodes that
  // must be alone first keeps them from draining the parallel ones mid-class; putting equal lease
  // sets next to each other lets shared holders overlap instead of alternating with exclusive ones.
  type Key = [number, number, number, string, string];
  const LAST = Number.MAX_SAFE_INTEGER;
  const byId = new Map(drafts.map((draft) => [draft.nodeId, draft]));
  const leases = (draft: OrderDraft): string => draft.resources.map((resource) => `${resource.id}:${resource.mode}`).join(',');
  const ownKey = (draft: OrderDraft): Key => {
    if (draft.role === 'cleanup') return [LAST, 0, 0, '', draft.nodeId];
    return [
      draft.role === 'test' ? classRank(draft.predictability) : LAST - 1,
      draft.isolation === 'unknown' ? 0 : 1,
      draft.cost.expectedMs,
      leases(draft),
      draft.nodeId,
    ];
  };
  const less = (left: Key, right: Key): boolean => {
    for (let index = 0; index < left.length; index += 1) {
      if (left[index] !== right[index]) return left[index]! < right[index]!;
    }
    return false;
  };
  const keys = new Map<string, Key>();
  for (const draft of drafts) {
    let best = ownKey(draft);
    if (draft.role !== 'cleanup') {
      // A prerequisite is as urgent as the most urgent node that waits for it.
      for (const dependent of transitiveDependents(draft.nodeId)) {
        const [rank, serial, expectedMs] = ownKey(byId.get(dependent)!);
        const candidate: Key = [rank, serial, expectedMs, best[3], draft.nodeId];
        if (less(candidate, best)) best = candidate;
      }
    }
    keys.set(draft.nodeId, best);
  }

  // Edges used for ordering: prerequisites, plus "a cleanup follows its setup and the setup's dependents".
  const before = new Map<string, Set<string>>(drafts.map((draft) => [draft.nodeId, new Set(requires.get(draft.nodeId) ?? [])]));
  for (const [cleanup, setup] of cleanupOf) {
    before.get(cleanup)!.add(setup);
    for (const dependent of transitiveDependents(setup)) if (dependent !== cleanup) before.get(cleanup)!.add(dependent);
  }
  const order = new Map<string, number>();
  const pending = new Set(drafts.map((draft) => draft.nodeId));
  while (pending.size > 0) {
    const ready = [...pending].filter((node) => [...before.get(node)!].every((prerequisite) => order.has(prerequisite)));
    if (ready.length === 0) {
      throw new ExecutionContractError('plan_cycle', 'node dependencies form a cycle', { nodes: [...pending].sort() });
    }
    const next = ready.reduce((best, candidate) => (less(keys.get(candidate)!, keys.get(best)!) ? candidate : best));
    order.set(next, order.size);
    pending.delete(next);
  }
  return order;
}

/** What a test runs as, without the history fields that change on every run. */
function definitionOf(record: TestRecord): Record<string, unknown> {
  const { lastRunAt: _lastRunAt, lastFailedAt: _lastFailedAt, passStreak: _passStreak, runs: _runs, note: _note, ...definition } = record;
  void _lastRunAt; void _lastFailedAt; void _passStreak; void _runs; void _note;
  return definition;
}

function posixPath(value: string): string {
  return value.replaceAll('\\', '/').replace(/^\.\//, '');
}
