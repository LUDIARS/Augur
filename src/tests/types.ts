import { z } from 'zod';

export const runnerIdSchema = z.enum(['vitest', 'cargo', 'gtest', 'unity', 'command']);
export const testKindSchema = z.enum(['regression', 'assurance', 'guardrail']);
export const testStatusSchema = z.enum(['candidate', 'active', 'probation', 'retired']);
export const originTypeSchema = z.enum(['pr', 'incident', 'experience', 'manual']);
export const testPrioritySchema = z.enum(['critical', 'high', 'medium', 'low']);

const repositoryFileSchema = z.string().min(1).superRefine((value, context) => {
  if (/^(?:[A-Za-z]:[\\/]|[/\\])/.test(value)) {
    context.addIssue({ code: z.ZodIssueCode.custom, message: 'must be repo-relative' });
  }
  if (value.includes('\\')) {
    context.addIssue({ code: z.ZodIssueCode.custom, message: 'must use POSIX separators' });
  }
  if (value.split('/').includes('..')) {
    context.addIssue({ code: z.ZodIssueCode.custom, message: 'must not contain ..' });
  }
});

const testIdPattern = /^t-[A-Za-z0-9-]+$/;

/** A host resource a test needs; the host policy (Revisor) says which ids exist. */
export const testResourceSchema = z.object({
  id: z.string().regex(/^[A-Za-z0-9._-]+$/),
  mode: z.enum(['shared', 'exclusive']),
  scope: z.enum(['worktree', 'host', 'service']),
}).strict();

export const testCostSchema = z.object({
  cpu: z.number().int().positive().optional(),
  ramMb: z.number().int().nonnegative().optional(),
  gpu: z.number().int().nonnegative().optional(),
  expectedMs: z.number().int().positive().optional(),
}).strict();

export const testEnvironmentSchema = z.object({
  profile: z.string().min(1).optional(),
  os: z.string().min(1).optional(),
  arch: z.string().min(1).optional(),
}).strict();

/** Execution declarations (ledger version 2). Every field is optional; see spec/data/test-registry.md §7. */
export const EXECUTION_DECLARATION_FIELDS = ['role', 'requires', 'cleanupOf', 'resources', 'isolation', 'cost', 'environment'] as const;

export const testRecordSchema = z.object({
  id: z.string().regex(testIdPattern),
  repository: z.string().min(1),
  name: z.string().min(1),
  file: repositoryFileSchema,
  selector: z.string().min(1).optional(),
  runner: runnerIdSchema,
  command: z.array(z.string()).min(1).optional(),
  kind: testKindSchema,
  domains: z.object({
    business: z.array(z.string()),
    program: z.array(z.string()).min(1),
  }).strict(),
  anchors: z.array(z.string()),
  uxRefs: z.array(z.string().min(1)).optional(),
  /** Elegantia antipattern ids (e.g. AP01) this test enforces. */
  elegantiaRefs: z.array(z.string().min(1)).optional(),
  origin: z.object({
    type: originTypeSchema,
    ref: z.string(),
    planId: z.string().optional(),
    authoredBy: z.enum(['session', 'claude-cli', 'human']).optional(),
  }).strict(),
  runtime: z.boolean(),
  always: z.boolean(),
  status: testStatusSchema,
  createdAt: z.string().datetime(),
  lastRunAt: z.string().datetime().optional(),
  lastFailedAt: z.string().datetime().optional(),
  passStreak: z.number().int().nonnegative(),
  runs: z.number().int().nonnegative(),
  retiredAt: z.string().datetime().optional(),
  retiredReason: z.string().optional(),
  tags: z.array(z.string()).optional(),
  note: z.string().optional(),
  role: z.enum(['test', 'setup', 'cleanup']).optional(),
  requires: z.array(z.string().regex(testIdPattern)).optional(),
  cleanupOf: z.string().regex(testIdPattern).optional(),
  resources: z.array(testResourceSchema).optional(),
  isolation: z.enum(['declared', 'unknown']).optional(),
  cost: testCostSchema.optional(),
  environment: testEnvironmentSchema.optional(),
}).strict().superRefine((value, context) => {
  if (value.runner === 'command' && value.command === undefined) {
    context.addIssue({
      code: z.ZodIssueCode.custom,
      path: ['command'],
      message: 'is required when runner is command',
    });
  }
});

export const verdictSchema = z.object({
  decision: z.enum(['accept', 'reject']),
  by: z.string().min(1),
  at: z.string().datetime(),
  note: z.string().optional(),
}).strict();

export const flagResultSchema = z.object({
  target: z.literal('revisor'),
  pullRequestId: z.string().min(1),
  at: z.string().datetime(),
  outcome: z.enum(['ok', 'not_supported', 'rejected', 'error']),
  detail: z.string().optional(),
}).strict();

export const runResultSchema = z.object({
  testId: z.string(),
  /** `not_run` and `cancelled` appear only in records sealed from an execution plan. */
  status: z.enum(['passed', 'failed', 'skipped', 'error', 'not_run', 'cancelled']),
  durationMs: z.number().nonnegative(),
  failureMessage: z.string().max(2000).optional(),
  outputTail: z.string().max(4000).optional(),
  /** Execution-plan node that produced this result. */
  nodeId: z.string().optional(),
  /** Machine reason for an error / not_run result (`timed_out`, `tree_changed`, `missing_outcome`, ...). */
  reason: z.string().optional(),
  /** Nodes whose failure kept this test from running. */
  blockedBy: z.array(z.string()).optional(),
}).strict();

export const runSubjectSchema = z.object({
  prHeadSha: z.string().regex(/^[0-9a-f]{40,64}$/i),
  baseSha: z.string().regex(/^[0-9a-f]{40,64}$/i),
  treeHash: z.string().regex(/^[0-9a-f]{40,64}$/i),
}).strict();

export const bundleKindSchema = z.enum(['pr', 'domain', 'all', 'ids']);

export const runRecordSchema = z.object({
  runId: z.string().startsWith('r-'),
  repository: z.string(),
  repoPath: z.string(),
  headSha: z.string(),
  branch: z.string().nullable(),
  bundle: z.object({
    kind: bundleKindSchema,
    selector: z.string().nullable(),
    testIds: z.array(z.string()),
    reason: z.record(z.string()),
  }).strict(),
  bus: z.string(),
  startedAt: z.string().datetime(),
  finishedAt: z.string().datetime(),
  durationMs: z.number().nonnegative(),
  results: z.array(runResultSchema),
  summary: z.object({
    total: z.number().int().nonnegative(),
    passed: z.number().int().nonnegative(),
    failed: z.number().int().nonnegative(),
    skipped: z.number().int().nonnegative(),
    error: z.number().int().nonnegative(),
    notRun: z.number().int().nonnegative().optional(),
    cancelled: z.number().int().nonnegative().optional(),
  }).strict(),
  status: z.enum(['passed', 'failed', 'error']),
  /** Present on records sealed from an execution plan (`augur tests seal`). */
  plan: z.object({
    executionPlanId: z.string(),
    planDigest: z.string(),
    definitionDigest: z.string(),
    generation: z.number().int().nonnegative(),
    subject: runSubjectSchema,
    bundles: z.array(z.string()),
    requiredTestIds: z.array(z.string()),
  }).strict().optional(),
  nodes: z.array(z.object({
    nodeId: z.string(),
    nodeRunId: z.string().nullable(),
    termination: z.string(),
    durationMs: z.number().nonnegative(),
  }).strict()).optional(),
  verdict: verdictSchema.optional(),
  flag: flagResultSchema.optional(),
  evidence: z.array(z.object({
    testId: z.string(),
    targetKind: z.enum(['scenario', 'use_case']),
    targetId: z.string(),
    evidenceId: z.string(),
    at: z.string().datetime(),
  }).strict()).optional(),
  unresolvedUxRefs: z.array(z.string().min(1)).optional(),
}).strict();

export const authoringBriefSchema = z.object({
  title: z.string().min(1),
  purpose: z.string().min(1),
  subject: z.object({
    symbol: z.string().min(1),
    file: repositoryFileSchema,
    line: z.number().int().nonnegative(),
    signature: z.string().min(1).optional(),
  }).strict(),
  risks: z.array(z.enum([
    'boundary',
    'memory_safety',
    'authorization',
    'state_transition',
    'concurrency',
    'contract',
  ])),
  exemplars: z.array(z.object({ file: repositoryFileSchema, name: z.string().min(1) }).strict()).max(2),
  mustAssert: z.array(z.string().min(1)).min(1),
  mustNot: z.array(z.string().min(1)).min(1),
  incident: z.object({
    log: z.string(),
    failure: z.string(),
    expectedAfterFix: z.string(),
  }).strict().optional(),
}).strict();

const budgetSchema = z.object({
  metric: z.string().min(1),
  threshold: z.number(),
  unit: z.string().min(1),
  percentile: z.number().optional(),
  scope: z.string().optional(),
}).strict();

export const testTargetSchema = z.object({
  key: z.string().min(1),
  kind: testKindSchema,
  priority: testPrioritySchema,
  domains: z.object({
    business: z.array(z.string()),
    program: z.array(z.string()).min(1),
  }).strict(),
  anchors: z.array(z.string()).min(1),
  impacted: z.array(z.string()),
  file: repositoryFileSchema,
  runner: runnerIdSchema,
  runtime: z.boolean(),
  brief: authoringBriefSchema,
  replaces: z.string().optional(),
  /** The budget a guardrail asserts (latency guardrails always carry one). */
  budget: budgetSchema.optional(),
  elegantiaRefs: z.array(z.string().min(1)).optional(),
}).strict();

export const guardrailSourcesSchema = z.object({
  webApi: z.boolean(),
  reasons: z.array(z.string()),
  /** Facts that could not be gathered (Anatomia entrypoints, catalog); recorded, never silently skipped. */
  diagnostics: z.array(z.string()),
  elegantia: z.object({
    status: z.enum(['ok', 'unresolved', 'unreachable', 'invalid', 'not_queried']),
    detail: z.string().optional(),
    baseUrl: z.string().optional(),
    refs: z.array(z.string()),
  }).strict(),
}).strict();

export const testPlanSchema = z.object({
  planId: z.string().startsWith('plan_'),
  repository: z.string().min(1),
  headSha: z.string(),
  source: z.object({
    type: z.enum(['pr', 'incident', 'experience']),
    ref: z.string(),
    analysis: z.string().optional(),
  }).strict(),
  status: z.enum(['ready', 'blocked_by_domain', 'empty']),
  blockers: z.array(z.string()),
  targets: z.array(testTargetSchema),
  dropped: z.array(z.object({
    target: testTargetSchema,
    reason: z.enum(['quota', 'covered', 'retired_equivalent', 'author_failed']),
  }).strict()),
  quota: z.record(z.object({
    max: z.number().int().positive(),
    active: z.number().int().nonnegative(),
    planned: z.number().int().nonnegative(),
  }).strict()),
  guardrailSources: guardrailSourcesSchema.optional(),
}).strict();

export const registerFromPlanResultSchema = z.object({
  registered: z.array(testRecordSchema),
  unmatched: z.array(z.object({ key: z.string(), file: repositoryFileSchema, title: z.string(), reason: z.string() }).strict()),
}).strict();

export const authorResultSchema = z.object({
  planId: z.string(),
  author: z.enum(['session', 'claude-cli']),
  briefs: z.array(z.object({ key: z.string(), file: repositoryFileSchema, brief: authoringBriefSchema }).strict()),
  authored: z.array(testRecordSchema),
  failed: z.array(z.object({ key: z.string(), reason: z.string() }).strict()),
  dropped: z.array(z.object({ target: testTargetSchema, reason: z.literal('author_failed') }).strict()),
  runId: z.string().optional(),
  beforeRunId: z.string().optional(),
}).strict();

export type RunnerId = z.infer<typeof runnerIdSchema>;
export type TestKind = z.infer<typeof testKindSchema>;
export type TestStatus = z.infer<typeof testStatusSchema>;
export type TestPriority = z.infer<typeof testPrioritySchema>;
export type TestRecord = z.infer<typeof testRecordSchema>;
export type Verdict = z.infer<typeof verdictSchema>;
export type FlagResult = z.infer<typeof flagResultSchema>;
export type RunResult = z.infer<typeof runResultSchema>;
export type RunSubject = z.infer<typeof runSubjectSchema>;
export type TestResource = z.infer<typeof testResourceSchema>;
export type BundleKind = z.infer<typeof bundleKindSchema>;
export type RunRecord = z.infer<typeof runRecordSchema>;
export type AuthoringBrief = z.infer<typeof authoringBriefSchema>;
export type TestTarget = z.infer<typeof testTargetSchema>;
export type TestPlan = z.infer<typeof testPlanSchema>;
export type GuardrailSources = z.infer<typeof guardrailSourcesSchema>;
export type RegisterFromPlanResult = z.infer<typeof registerFromPlanResultSchema>;
export type AuthorResult = z.infer<typeof authorResultSchema>;

export interface RunQuery {
  repository?: string | undefined;
  headSha?: string | undefined;
  bundleKind?: BundleKind | undefined;
  since?: string | undefined;
  status?: RunRecord['status'] | undefined;
}

export interface RegisterInput {
  repoPath: string;
  file: string;
  name: string;
  runner: RunnerId;
  selector?: string;
  command?: string[];
  kind?: TestKind;
  program: string[];
  business?: string[];
  anchors?: string[];
  uxRefs?: string[];
  runtime?: boolean;
  always?: boolean;
}

export interface RunInput {
  repository?: string | undefined;
  repoPath?: string | undefined;
  bundle: string | { kind: BundleKind; selector?: string | null | undefined };
  head?: string | undefined;
  bus?: string | undefined;
  cached?: boolean | undefined;
  promote?: boolean | undefined;
  forRevisor?: boolean | undefined;
  /** Internal reservation used by the HTTP async adapter. */
  runId?: string | undefined;
}

export interface PraeformaEvidenceResult {
  attempted: number;
  registered: number;
  skipped: number;
  failed: Array<{ testId: string; targetId: string; message: string }>;
  unresolvedUxRefs: string[];
  evidence: RunRecord['evidence'];
  planned: Array<{ testId: string; targetKind: 'scenario' | 'use_case'; targetId: string; body: Record<string, unknown> }>;
  dryRun: boolean;
}

export interface LintResult { valid: boolean; errors: string[] }
export interface SweepResult { changes: Array<{ id: string; from: TestStatus; to: TestStatus; reason: string }>; applied: boolean }
export interface PruneResult { files: string[]; applied: boolean }

export function deriveRunStatus(results: readonly RunResult[]): RunRecord['status'] {
  if (results.some((result) => result.status === 'failed')) return 'failed';
  if (results.some((result) => result.status === 'error')) return 'error';
  if (results.some((result) => result.status === 'passed')) return 'passed';
  return 'error';
}
