// "Pass predictability": how far a test's history lets us say, before running it, that it will pass.
// The class orders the plan (least predictable first) and feeds Revisor's advisory prediction.
// It never decides a verification result. Thresholds are provisional (spec/interface/execution-plan.md §5).
import type { RunRecord, TestRecord } from '../types.ts';
import { PREDICTABILITY_CLASSES, type PredictabilityClass, type TestPredictability } from './types.ts';

export const PREDICTABILITY_WINDOW = 20;
export const MIN_SAMPLES = 3;
export const VOLATILE_FLIPS = 2;
export const STABLE_PASS_RATE = 0.9;
export const DURATION_SAMPLES = 5;

export interface HistorySample { status: 'passed' | 'failed' | 'error'; durationMs: number }

/** Newest first, per test. skipped / not_run / cancelled say nothing about passing and are left out. */
export function collectHistory(runs: readonly RunRecord[], testIds: ReadonlySet<string>): Map<string, HistorySample[]> {
  const newestFirst = [...runs].sort((left, right) => (
    right.startedAt.localeCompare(left.startedAt) || right.runId.localeCompare(left.runId)
  ));
  const history = new Map<string, HistorySample[]>();
  for (const run of newestFirst) {
    for (const result of run.results) {
      if (!testIds.has(result.testId)) continue;
      if (result.status !== 'passed' && result.status !== 'failed' && result.status !== 'error') continue;
      const samples = history.get(result.testId) ?? [];
      if (samples.length < PREDICTABILITY_WINDOW) samples.push({ status: result.status, durationMs: result.durationMs });
      history.set(result.testId, samples);
    }
  }
  return history;
}

export interface PredictabilityContext {
  declarationChanged: boolean;
  /** Anchors the change touches; undefined when the caller did not say. */
  changedAnchors?: ReadonlySet<string> | undefined;
  /** Repo-relative paths the change touches; undefined when the caller did not say. */
  changedPaths?: ReadonlySet<string> | undefined;
}

export function assessPredictability(
  test: TestRecord,
  samples: readonly HistorySample[],
  context: PredictabilityContext,
): TestPredictability {
  const passes = samples.filter((sample) => sample.status === 'passed').length;
  const passRate = samples.length === 0 ? null : passes / samples.length;
  let flips = 0;
  for (let index = 1; index < samples.length; index += 1) {
    if ((samples[index]!.status === 'passed') !== (samples[index - 1]!.status === 'passed')) flips += 1;
  }
  const lastStatus = samples[0]?.status ?? null;
  const proximity = context.changedAnchors === undefined
    ? 'unknown'
    : test.anchors.some((anchor) => context.changedAnchors!.has(anchor)) ? 'changed' : 'unrelated';
  const selfChanged = context.changedPaths?.has(test.file) === true;

  let assessed: PredictabilityClass;
  if (lastStatus === 'failed' || lastStatus === 'error') assessed = 'failing';
  else if (samples.length < MIN_SAMPLES || context.declarationChanged || selfChanged || test.status === 'candidate') assessed = 'unknown';
  else if (flips >= VOLATILE_FLIPS || (passRate ?? 0) < STABLE_PASS_RATE) assessed = 'volatile';
  else if (proximity === 'changed') assessed = 'exposed';
  else assessed = 'stable';

  return {
    class: assessed,
    passRate,
    samples: samples.length,
    flips,
    lastStatus,
    proximity,
    expectedMs: median(samples.map((sample) => sample.durationMs).filter((duration) => duration > 0).slice(0, DURATION_SAMPLES)),
  };
}

export function classRank(value: PredictabilityClass): number {
  return PREDICTABILITY_CLASSES.indexOf(value);
}

/** The class that starts earliest among the given ones. */
export function earliestClass(classes: readonly PredictabilityClass[]): PredictabilityClass {
  return classes.reduce<PredictabilityClass>((best, candidate) => (classRank(candidate) < classRank(best) ? candidate : best), 'stable');
}

function median(values: readonly number[]): number | null {
  if (values.length === 0) return null;
  const sorted = [...values].sort((left, right) => left - right);
  const middle = Math.floor(sorted.length / 2);
  return sorted.length % 2 === 1 ? sorted[middle]! : (sorted[middle - 1]! + sorted[middle]!) / 2;
}
