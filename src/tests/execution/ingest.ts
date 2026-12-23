// `augur tests ingest` / `seal`: reads what Revisor's executor reports per node and derives test
// results and the sealed run record. Stateless except for the record `seal` stores.
// spec/interface/execution-plan.md §6.
import { createHash } from 'node:crypto';
import { existsSync, readdirSync, readFileSync, statSync } from 'node:fs';
import { dirname, isAbsolute, join, relative, resolve } from 'node:path';
import type { RunStore } from '../run-store.ts';
import { createRunId } from '../run.ts';
import { getRunner } from '../runners/index.ts';
import { runRecordSchema, type RunRecord, type RunResult, type TestRecord } from '../types.ts';
import { planDigestOf } from './plan.ts';
import {
  EXECUTION_PLAN_SCHEMA,
  ExecutionContractError,
  executionPlanSchema,
  NODE_OUTCOME_SCHEMA,
  nodeOutcomeSchema,
  type ExecutionPlan,
  type NodeOutcome,
  type PlanNode,
} from './types.ts';

export interface LoadedOutcome { outcome: NodeOutcome; directory: string }

/** Reads a plan file and proves it is the plan Augur issued (the digest covers every field Revisor acts on). */
export function readPlanFile(path: string): ExecutionPlan {
  const raw = readJson(path, 'plan_digest_mismatch');
  const schema = (raw as { schema?: unknown } | null)?.schema;
  if (schema !== EXECUTION_PLAN_SCHEMA) {
    throw new ExecutionContractError('schema_unsupported', `execution plan schema ${String(schema)} is not supported`, { supported: [EXECUTION_PLAN_SCHEMA] });
  }
  const parsed = executionPlanSchema.safeParse(raw);
  if (!parsed.success) {
    throw new ExecutionContractError('plan_digest_mismatch', 'plan file does not match the execution plan schema', {
      issues: parsed.error.issues.map((issue) => `${issue.path.join('.')}: ${issue.message}`),
    });
  }
  const actual = planDigestOf(parsed.data);
  if (actual !== parsed.data.planDigest) {
    throw new ExecutionContractError('plan_digest_mismatch', 'plan file content does not match its planDigest', {
      expected: parsed.data.planDigest,
      actual,
    });
  }
  return parsed.data;
}

export function readOutcomeFile(path: string): LoadedOutcome {
  const raw = readJson(path, 'outcome_invalid');
  const schema = (raw as { schema?: unknown } | null)?.schema;
  if (typeof schema === 'string' && schema.startsWith('revisor.node-outcome/') && schema !== NODE_OUTCOME_SCHEMA) {
    throw new ExecutionContractError('schema_unsupported', `node outcome schema ${schema} is not supported`, { supported: [NODE_OUTCOME_SCHEMA] });
  }
  const parsed = nodeOutcomeSchema.safeParse(raw);
  if (!parsed.success) {
    throw new ExecutionContractError('outcome_invalid', `node outcome ${path} is malformed`, {
      issues: parsed.error.issues.map((issue) => `${issue.path.join('.')}: ${issue.message}`),
    });
  }
  return { outcome: parsed.data, directory: dirname(resolve(path)) };
}

/** Test-level results of one node. Never a pass unless the runner's own output says so. */
export function ingestOutcome(plan: ExecutionPlan, loaded: LoadedOutcome): RunResult[] {
  const { outcome } = loaded;
  if (outcome.planDigest !== plan.planDigest || outcome.executionPlanId !== plan.executionPlanId) {
    throw new ExecutionContractError('plan_digest_mismatch', `node outcome ${outcome.nodeId} belongs to another plan`, {
      expected: plan.planDigest,
      actual: outcome.planDigest,
    });
  }
  const node = plan.nodes.find((candidate) => candidate.nodeId === outcome.nodeId);
  if (node === undefined) throw new ExecutionContractError('node_unknown', `node ${outcome.nodeId} is not in the plan`, { nodeId: outcome.nodeId });
  const durationMs = Math.max(0, Date.parse(outcome.finishedAt) - Date.parse(outcome.startedAt));
  const uniform = (status: RunResult['status'], reason: string, message: string): RunResult[] => node.testIds.map((testId) => ({
    testId,
    status,
    durationMs: status === 'not_run' || status === 'cancelled' ? 0 : durationMs,
    nodeId: node.nodeId,
    reason,
    ...(status === 'error' ? { failureMessage: message.slice(0, 2000) } : {}),
    ...(status === 'not_run' && outcome.blockedBy !== undefined ? { blockedBy: [...outcome.blockedBy] } : {}),
  }));

  const verified = (planValue: ExecutionPlan, nodeValue: PlanNode, value: NodeOutcome): RunResult[] | undefined => {
    if (value.treeHashAtStart === undefined || value.treeHashAtEnd === undefined) {
      throw new ExecutionContractError('outcome_invalid', `node ${nodeValue.nodeId} ran but reports no tree hashes`, { nodeId: nodeValue.nodeId });
    }
    const subjectTree = planValue.subject.treeHash.toLowerCase();
    if (value.treeHashAtStart.toLowerCase() !== subjectTree || value.treeHashAtEnd.toLowerCase() !== subjectTree) {
      return uniform('error', 'tree_changed', `tested tree ${value.treeHashAtStart} -> ${value.treeHashAtEnd} is not the subject tree ${planValue.subject.treeHash}`);
    }
    for (const field of ['os', 'arch', 'profile'] as const) {
      const wanted = nodeValue.environment[field];
      if (wanted !== undefined && value.environment?.[field] !== wanted) {
        return uniform('error', 'environment_mismatch', `node needs ${field} ${wanted}, ran on ${String(value.environment?.[field])}`);
      }
    }
    return undefined;
  };

  switch (outcome.termination) {
    case 'not_started': return uniform('not_run', 'prerequisite_not_met', '');
    case 'cancelled': return uniform('cancelled', 'cancelled', '');
    case 'launch_failed': return uniform('error', 'launch_failed', 'the node could not be launched');
    case 'timed_out': return verified(plan, node, outcome) ?? uniform('error', 'timed_out', 'runner timed out');
    case 'output_overflow': return verified(plan, node, outcome) ?? uniform('error', 'output_overflow', 'runner output passed the cap');
    case 'exited': break;
    default: return uniform('error', 'unknown_termination', `unknown termination ${outcome.termination}`);
  }

  const mismatch = verified(plan, node, outcome);
  if (mismatch !== undefined) return mismatch;
  if (typeof outcome.exitCode !== 'number' || outcome.stdout === undefined || outcome.stderr === undefined) {
    throw new ExecutionContractError('outcome_invalid', `node ${node.nodeId} exited but reports no exit code or logs`, { nodeId: node.nodeId });
  }
  const stdout = readLog(loaded.directory, outcome.stdout, node.nodeId);
  const stderr = readLog(loaded.directory, outcome.stderr, node.nodeId);
  const tests = node.testIds.map((testId) => ({ id: testId, ...plan.tests[testId]! }) as unknown as TestRecord);
  const parsed = getRunner(node.runner).parse(
    { runner: node.runner, argv: node.launch.argv, tests },
    { exitCode: outcome.exitCode, stdout, stderr, timedOut: false },
  );
  const byId = new Map(parsed.map((result) => [result.testId, result]));
  return node.testIds.map((testId) => {
    const result = byId.get(testId);
    if (result === undefined) {
      return { testId, status: 'error' as const, durationMs, nodeId: node.nodeId, reason: 'missing_result', failureMessage: 'the runner reported no result for this test' };
    }
    return { ...result, durationMs: result.durationMs === 0 ? durationMs : result.durationMs, nodeId: node.nodeId };
  });
}

export interface SealInput { plan: ExecutionPlan; outcomesDirectory: string; repoPath: string }
export interface SealDependencies { store: RunStore; now?: () => Date }

/** One record for the whole plan. It is passed only when every required test passed. */
export async function sealPlan(input: SealInput, dependencies: SealDependencies): Promise<RunRecord> {
  const { plan } = input;
  const directory = resolve(input.outcomesDirectory);
  if (!existsSync(directory) || !statSync(directory).isDirectory()) {
    throw new ExecutionContractError('outcome_invalid', `outcomes directory not found: ${directory}`);
  }
  const outcomes = new Map<string, LoadedOutcome>();
  for (const name of readdirSync(directory).filter((entry) => entry.endsWith('.json')).sort()) {
    const path = join(directory, name);
    const raw = readJson(path, 'outcome_invalid');
    const schema = (raw as { schema?: unknown } | null)?.schema;
    if (typeof schema !== 'string' || !schema.startsWith('revisor.node-outcome/')) continue; // not an outcome file
    const loaded = readOutcomeFile(path);
    if (outcomes.has(loaded.outcome.nodeId)) {
      throw new ExecutionContractError('outcome_duplicate', `node ${loaded.outcome.nodeId} has more than one outcome`, { nodeId: loaded.outcome.nodeId });
    }
    outcomes.set(loaded.outcome.nodeId, loaded);
  }
  const generations = new Set([...outcomes.values()].map((loaded) => loaded.outcome.generation));
  if (generations.size > 1) {
    throw new ExecutionContractError('outcome_invalid', 'outcomes of more than one generation were given', { generations: [...generations].sort() });
  }

  const results: RunResult[] = [];
  const nodes: NonNullable<RunRecord['nodes']> = [];
  for (const loaded of outcomes.values()) {
    if (!plan.nodes.some((node) => node.nodeId === loaded.outcome.nodeId)) ingestOutcome(plan, loaded); // throws node_unknown / digest mismatch
  }
  for (const node of plan.nodes) {
    const loaded = outcomes.get(node.nodeId);
    if (loaded === undefined) {
      results.push(...node.testIds.map((testId) => ({ testId, status: 'not_run' as const, durationMs: 0, nodeId: node.nodeId, reason: 'missing_outcome' })));
      nodes.push({ nodeId: node.nodeId, nodeRunId: null, termination: 'missing', durationMs: 0 });
      continue;
    }
    results.push(...ingestOutcome(plan, loaded));
    nodes.push({
      nodeId: node.nodeId,
      nodeRunId: loaded.outcome.nodeRunId ?? null,
      termination: loaded.outcome.termination,
      durationMs: Math.max(0, Date.parse(loaded.outcome.finishedAt) - Date.parse(loaded.outcome.startedAt)),
    });
  }

  const now = (dependencies.now ?? (() => new Date()))();
  const times = [...outcomes.values()].map((loaded) => loaded.outcome);
  const startedAt = times.length === 0 ? now.toISOString() : times.map((outcome) => outcome.startedAt).sort()[0]!;
  const finishedAt = times.length === 0 ? now.toISOString() : times.map((outcome) => outcome.finishedAt).sort().at(-1)!;
  const record = runRecordSchema.parse({
    runId: createRunId(now),
    repository: plan.repository,
    repoPath: resolve(input.repoPath),
    headSha: plan.subject.prHeadSha,
    branch: null,
    bundle: { kind: 'ids', selector: null, testIds: results.map((result) => result.testId), reason: plan.reason },
    bus: 'execution-plan',
    startedAt,
    finishedAt,
    durationMs: Math.max(0, Date.parse(finishedAt) - Date.parse(startedAt)),
    results,
    summary: {
      total: results.length,
      passed: count(results, 'passed'),
      failed: count(results, 'failed'),
      skipped: count(results, 'skipped'),
      error: count(results, 'error'),
      notRun: count(results, 'not_run'),
      cancelled: count(results, 'cancelled'),
    },
    status: sealedStatus(plan.requiredTestIds, results),
    plan: {
      executionPlanId: plan.executionPlanId,
      planDigest: plan.planDigest,
      definitionDigest: plan.definitionDigest,
      generation: [...generations][0] ?? 0,
      subject: plan.subject,
      bundles: plan.bundles,
      requiredTestIds: plan.requiredTestIds,
    },
    nodes,
  });
  await dependencies.store.put(record);
  return record;
}

/** failed if a required test failed; passed only if every required test passed; error otherwise. */
export function sealedStatus(requiredTestIds: readonly string[], results: readonly RunResult[]): RunRecord['status'] {
  const byId = new Map(results.map((result) => [result.testId, result.status]));
  if (requiredTestIds.some((testId) => byId.get(testId) === 'failed')) return 'failed';
  if (requiredTestIds.length > 0 && requiredTestIds.every((testId) => byId.get(testId) === 'passed')) return 'passed';
  return 'error';
}

function count(results: readonly RunResult[], status: RunResult['status']): number {
  return results.filter((result) => result.status === status).length;
}

function readLog(directory: string, log: { file: string; sha256: string; size: number }, nodeId: string): string {
  const path = resolve(directory, log.file);
  const relation = relative(directory, path);
  if (isAbsolute(log.file) || relation.startsWith('..') || isAbsolute(relation) || !existsSync(path)) {
    throw new ExecutionContractError('outcome_invalid', `node ${nodeId}: log ${log.file} is missing or outside the outcomes directory`, { nodeId });
  }
  const bytes = readFileSync(path);
  if (bytes.length !== log.size || createHash('sha256').update(bytes).digest('hex') !== log.sha256) {
    throw new ExecutionContractError('outcome_invalid', `node ${nodeId}: log ${log.file} does not match its recorded size and hash`, { nodeId });
  }
  return bytes.toString('utf8');
}

function readJson(path: string, code: 'plan_digest_mismatch' | 'outcome_invalid'): unknown {
  try {
    return JSON.parse(readFileSync(path, 'utf8')) as unknown;
  } catch (error) {
    throw new ExecutionContractError(code, `cannot read ${path}: ${error instanceof Error ? error.message : String(error)}`);
  }
}
