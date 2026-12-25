import { existsSync } from 'node:fs';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { z } from 'zod';
import { runChild } from '../bus/child.ts';

export class AnatomiaUnavailableError extends Error {
  readonly exitCode = 2;
  constructor(message: string) {
    super(message);
    this.name = 'AnatomiaUnavailableError';
  }
}

export class AnatomiaInvocationError extends Error {
  readonly exitCode = 2;
  constructor(message: string) {
    super(message);
    this.name = 'AnatomiaInvocationError';
  }
}

const symbolHitSchema = z.object({
  name: z.string(),
  signature: z.string(),
  filePath: z.string(),
  startLine: z.number().int().nonnegative(),
  endLine: z.number().int().nonnegative(),
  anchor: z.string().nullable(),
  fanIn: z.number().int().nonnegative(),
  fanOut: z.number().int().nonnegative(),
}).passthrough();

const symbolHitsSchema = z.object({ hits: z.array(symbolHitSchema) }).passthrough();

const programDiagnosisSchema = z.object({
  modules: z.array(z.object({
    moduleId: z.string(),
    layer: z.string().nullable(),
    files: z.array(z.string()),
  }).passthrough()),
  totals: z.object({ unclassifiedModules: z.number().int().nonnegative() }).passthrough(),
}).passthrough();

const diffFunctionSchema = z.object({
  anchor: z.string().nullable(),
  name: z.string(),
  line: z.number().int().nonnegative(),
  signature: z.string().optional(),
}).passthrough();

const prDiffReviewSchema = z.object({
  temporary: z.literal(true),
  diff: z.object({
    available: z.boolean(),
    head: z.string().nullable().optional(),
    files: z.array(z.object({
      path: z.string(),
      status: z.enum(['added', 'deleted', 'modified']),
      added: z.array(diffFunctionSchema),
      changed: z.array(diffFunctionSchema),
      removed: z.array(diffFunctionSchema),
    }).passthrough()),
    anchors: z.object({
      added: z.array(z.string()),
      changed: z.array(z.string()),
      all: z.array(z.string()),
    }).passthrough(),
  }).passthrough(),
  domain: z.object({
    targetDomains: z.array(z.object({ name: z.string(), changedAnchors: z.array(z.string()) }).passthrough()),
    dualLayer: z.object({ unclassifiedAnchors: z.array(z.string()) }).passthrough(),
  }).passthrough(),
  quality: z.object({
    changedFunctions: z.array(z.object({
      anchor: z.string(),
      cyclomatic: z.number().nonnegative(),
      fanIn: z.number().int().nonnegative(),
      fanOut: z.number().int().nonnegative(),
    }).passthrough()),
  }).passthrough(),
  architecture: z.object({
    changedViolations: z.array(z.object({
      severity: z.string(),
      locations: z.array(z.object({ anchor: z.string() }).passthrough()),
    }).passthrough()),
  }).passthrough(),
}).passthrough();

// `pr-review --caller-depth <n>`. An Anatomia without that flag ignores it and omits the field,
// so this is read apart from the review contract and its absence is never an error.
const callerImpactSchema = z.object({
  callerDepth: z.number().int().nonnegative(),
  callers: z.record(z.array(z.string())),
});

const entryPointGraphSchema = z.object({
  entries: z.array(z.object({
    id: z.string(),
    classes: z.array(z.string()),
    symbol: z.object({
      anchor: z.string(),
      name: z.string(),
      path: z.string(),
      line: z.number().int().nonnegative(),
    }).passthrough(),
    reasons: z.array(z.string()).optional(),
  }).passthrough()),
}).passthrough();

export type AnatomiaSymbolHit = z.infer<typeof symbolHitSchema>;
export type EntryPointGraph = z.infer<typeof entryPointGraphSchema>;
export type ProgramDomainDiagnosis = z.infer<typeof programDiagnosisSchema>;
export type PrDiffReview = z.infer<typeof prDiffReviewSchema>;

export interface PrImpact {
  analysis: PrDiffReview;
  changedAnchors: string[];
  impactedAnchors: string[];
}

export async function analyzePr(repoPath: string, base?: string, callerDepth = 2): Promise<PrImpact> {
  const analysis = await prReview(repoPath, base, callerDepth);
  const changedAnchors = extractChangedAnchors(analysis);
  const reported = reportedCallers(analysis, callerDepth);
  const direct = new Set(changedAnchors);
  const known = changedAnchors.filter((anchor) => reported.has(anchor));
  const impactedAnchors = uniqueStrings([
    ...known.flatMap((anchor) => reported.get(anchor)!.filter((caller) => !direct.has(caller))),
    ...(await collectCallers(repoPath, changedAnchors.filter((anchor) => !reported.has(anchor)), callerDepth))
      .filter((caller) => !direct.has(caller)),
  ]);
  return { analysis, changedAnchors, impactedAnchors };
}

/** With `callerDepth`, Anatomia is asked to list the changed functions' callers in the same run. */
export async function prReview(repoPath: string, base?: string, callerDepth?: number): Promise<PrDiffReview> {
  const args = ['pr-review', '--repo', resolve(repoPath), '--json'];
  if (base !== undefined && base !== '') args.push('--base', base);
  if (callerDepth !== undefined) args.push('--caller-depth', String(callerDepth));
  return prDiffReviewSchema.parse(await runAnatomia(args));
}

/**
 * Callers the review already lists, by changed anchor. Empty when the review has none for exactly
 * this depth (an older Anatomia, or a review made elsewhere); ask `callers` for the anchors it lacks.
 */
export function reportedCallers(analysis: PrDiffReview, callerDepth: number): ReadonlyMap<string, readonly string[]> {
  const impact = callerImpactSchema.safeParse((analysis as Record<string, unknown>).impact);
  if (!impact.success || impact.data.callerDepth !== callerDepth) return new Map();
  return new Map(Object.entries(impact.data.callers));
}

export async function domainsProgram(repoPath: string): Promise<ProgramDomainDiagnosis> {
  return programDiagnosisSchema.parse(await runAnatomia(['domains', 'program', '--repo', resolve(repoPath), '--json']));
}

export async function entrypoints(repoPath: string): Promise<EntryPointGraph> {
  return entryPointGraphSchema.parse(await runAnatomia(['entrypoints', '--repo', resolve(repoPath), '--json']));
}

/** Backward-compatible T1 name. */
export const programDomains = domainsProgram;

export async function callers(name: string, repoPath: string, depth = 1): Promise<AnatomiaSymbolHit[]> {
  const seen = new Set<string>();
  const output: AnatomiaSymbolHit[] = [];
  let frontier = [name];
  for (let level = 0; level < depth && frontier.length > 0; level += 1) {
    const next: string[] = [];
    for (const symbol of [...frontier].sort()) {
      const response = symbolHitsSchema.parse(await runAnatomia([
        'callers', symbol, '--repo', resolve(repoPath), '--limit', '1000', '--json',
      ]));
      for (const hit of response.hits) {
        if (hit.anchor === null || seen.has(hit.anchor)) continue;
        seen.add(hit.anchor);
        output.push(hit);
        if (hit.fanIn > 0) next.push(hit.anchor);
      }
    }
    frontier = next;
  }
  return output.sort((left, right) => (left.anchor ?? '').localeCompare(right.anchor ?? ''));
}

export async function find(name: string, repoPath: string): Promise<AnatomiaSymbolHit[]> {
  const output = await runAnatomia(['find', name, '--repo', resolve(repoPath), '--limit', '1000', '--json']);
  return symbolHitsSchema.parse(output).hits;
}

export async function where(task: string, repoPath: string): Promise<unknown> {
  return await runAnatomia(['where', '--task', task, '--repo', resolve(repoPath), '--json']);
}

export async function collectCallers(repoPath: string, anchors: readonly string[], depth: number): Promise<string[]> {
  const direct = new Set(anchors);
  const impacted = new Set<string>();
  for (const anchor of [...anchors].sort()) {
    for (const hit of await callers(anchor, repoPath, depth)) {
      if (hit.anchor !== null && !direct.has(hit.anchor)) impacted.add(hit.anchor);
    }
  }
  return [...impacted].sort();
}

/** The longest one start may take. 4,810 files took two minutes. */
const ANATOMIA_TIMEOUT_MS = 900_000;
const MAX_ANATOMIA_OUTPUT = 512 * 1024 * 1024;

export async function runAnatomia(args: readonly string[], timeoutMs = ANATOMIA_TIMEOUT_MS): Promise<unknown> {
  const directory = resolve(process.env.AUGUR_ANATOMIA_DIR ?? defaultAnatomiaDirectory());
  const cli = resolve(directory, 'bin', 'anatomia.mjs');
  if (!existsSync(cli)) throw new AnatomiaUnavailableError(`Anatomia CLI not found: ${cli}`);
  const output = await spawnJson(process.execPath, [cli, ...args], timeoutMs);
  try {
    return JSON.parse(output) as unknown;
  } catch (error) {
    throw new AnatomiaInvocationError(`Anatomia returned invalid JSON: ${messageOf(error)}`);
  }
}

export function parsePrDiffReview(value: unknown): PrDiffReview {
  return prDiffReviewSchema.parse(value);
}

export function extractChangedAnchors(value: unknown): string[] {
  const parsed = prDiffReviewSchema.parse(value);
  return uniqueStrings([...parsed.diff.anchors.added, ...parsed.diff.anchors.changed]);
}

async function spawnJson(command: string, args: readonly string[], timeoutMs: number): Promise<string> {
  const result = await runChild({ command, args, timeoutMs, maxStdout: MAX_ANATOMIA_OUTPUT });
  if (result.startError !== undefined) throw new AnatomiaUnavailableError(`Anatomia failed to start: ${result.startError.message}`);
  if (result.timedOut) throw new AnatomiaInvocationError(`Anatomia timed out after ${timeoutMs}ms`);
  if (result.outputLimit) throw new AnatomiaInvocationError('Anatomia output is too large');
  if (result.exitCode !== 0) {
    throw new AnatomiaInvocationError(`Anatomia exited ${result.exitCode ?? 'by signal'}: ${result.stderr.slice(-2000)}`);
  }
  return result.stdout;
}

function defaultAnatomiaDirectory(): string {
  return resolve(dirname(fileURLToPath(import.meta.url)), '..', '..', '..', 'Anatomia');
}

function uniqueStrings(values: readonly string[]): string[] {
  return [...new Set(values)].sort();
}

function messageOf(error: unknown): string {
  return error instanceof Error ? error.message : String(error);
}
