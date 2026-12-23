// Shared contract between Augur (plans, interprets) and Revisor (launches): the execution plan,
// the node outcome Revisor reports back, the host policy and the error codes.
// spec/interface/execution-plan.md is the source of truth for every field here.
import { z } from 'zod';
import { runSubjectSchema, runnerIdSchema, testResourceSchema } from '../types.ts';

export const EXECUTION_PLAN_SCHEMA = 'augur.execution-plan/1';
export const NODE_OUTCOME_SCHEMA = 'revisor.node-outcome/1';
export const TEST_POLICY_SCHEMA = 'revisor.test-policy/1';
export const ORDERING_POLICY = 'least-predictable-first/1';

export const EXECUTION_ERROR_CODES = [
  'schema_unsupported',
  'ledger_version_unsupported',
  'ledger_invalid',
  'plan_cycle',
  'plan_unknown_requirement',
  'plan_duplicate_id',
  'plan_invalid_role',
  'policy_unknown_resource',
  'policy_unknown_environment',
  'subject_head_mismatch',
  'plan_digest_mismatch',
  'node_unknown',
  'outcome_invalid',
  'outcome_duplicate',
  'internal',
] as const;
export type ExecutionErrorCode = typeof EXECUTION_ERROR_CODES[number];

/** A contract violation the caller can act on. `internal` exits 2, every other code exits 1. */
export class ExecutionContractError extends Error {
  readonly code: ExecutionErrorCode;
  readonly details: Record<string, unknown>;
  readonly exitCode: number;

  constructor(code: ExecutionErrorCode, message: string, details: Record<string, unknown> = {}) {
    super(message);
    this.name = 'ExecutionContractError';
    this.code = code;
    this.details = details;
    this.exitCode = code === 'internal' ? 2 : 1;
  }
}

/** Start order: the earlier a class, the earlier its nodes start. */
export const PREDICTABILITY_CLASSES = ['failing', 'unknown', 'volatile', 'exposed', 'stable'] as const;
export const predictabilityClassSchema = z.enum(PREDICTABILITY_CLASSES);
export type PredictabilityClass = z.infer<typeof predictabilityClassSchema>;

export const testPredictabilitySchema = z.object({
  class: predictabilityClassSchema,
  /** passes / samples over the window; null without samples. Recorded for calibration, not used to decide. */
  passRate: z.number().min(0).max(1).nullable(),
  samples: z.number().int().nonnegative(),
  flips: z.number().int().nonnegative(),
  lastStatus: z.enum(['passed', 'failed', 'error']).nullable(),
  proximity: z.enum(['changed', 'unrelated', 'unknown']),
  /** Median of the recent durations; null without history. */
  expectedMs: z.number().nonnegative().nullable(),
}).strict();
export type TestPredictability = z.infer<typeof testPredictabilitySchema>;

const stopSchema = z.discriminatedUnion('mode', [
  z.object({ mode: z.literal('kill-tree') }).strict(),
  z.object({ mode: z.literal('command'), argv: z.array(z.string()).min(1), graceMs: z.number().int().nonnegative() }).strict(),
  z.object({ mode: z.literal('none') }).strict(),
]);

export const launchSchema = z.object({
  argv: z.array(z.string()).min(1),
  /** Relative to the worktree. */
  cwd: z.string().min(1),
  envAllow: z.array(z.string()),
  timeoutMs: z.number().int().positive(),
  stop: stopSchema,
}).strict();

export const nodeEnvironmentSchema = z.object({
  profile: z.string().optional(),
  os: z.string().optional(),
  arch: z.string().optional(),
  cloud: z.boolean(),
}).strict();

export const planNodeSchema = z.object({
  nodeId: z.string().regex(/^n-[0-9a-f]{12}$/),
  /** Start priority, 0 first. Unique; a node's prerequisites always have a smaller order. */
  order: z.number().int().nonnegative(),
  role: z.enum(['test', 'setup', 'cleanup']),
  runner: runnerIdSchema,
  bus: z.string(),
  testIds: z.array(z.string()).min(1),
  requires: z.array(z.string()),
  cleanupOf: z.string().optional(),
  resources: z.array(testResourceSchema),
  isolation: z.enum(['declared', 'unknown']),
  declarationChanged: z.boolean(),
  /** The earliest class among the node's tests. */
  predictability: predictabilityClassSchema,
  environment: nodeEnvironmentSchema,
  cost: z.object({
    cpu: z.number().int().positive(),
    ramMb: z.number().int().nonnegative(),
    gpu: z.number().int().nonnegative(),
    expectedMs: z.number().nonnegative(),
    expectedMsSource: z.enum(['history', 'declared', 'default']),
  }).strict(),
  launch: launchSchema,
}).strict();
export type PlanNode = z.infer<typeof planNodeSchema>;

export const executionPlanSchema = z.object({
  schema: z.literal(EXECUTION_PLAN_SCHEMA),
  executionPlanId: z.string().startsWith('xp_'),
  createdAt: z.string().datetime(),
  planDigest: z.string().regex(/^[0-9a-f]{64}$/),
  repository: z.string().min(1),
  subject: runSubjectSchema,
  definitionDigest: z.string().regex(/^[0-9a-f]{64}$/),
  bundles: z.array(z.string()).min(1),
  requiredTestIds: z.array(z.string()),
  selectedBy: z.record(z.array(z.string())),
  reason: z.record(z.string()),
  ordering: z.object({ policy: z.literal(ORDERING_POLICY) }).strict(),
  /** What `ingest` needs to read a runner's output without the ledger. */
  tests: z.record(z.object({
    name: z.string(),
    file: z.string(),
    selector: z.string().optional(),
    role: z.enum(['test', 'setup', 'cleanup']),
  }).strict()),
  predictability: z.record(testPredictabilitySchema),
  nodes: z.array(planNodeSchema),
}).strict();
export type ExecutionPlan = z.infer<typeof executionPlanSchema>;

export const TERMINATIONS = ['exited', 'timed_out', 'cancelled', 'not_started', 'launch_failed', 'output_overflow'] as const;
export type Termination = typeof TERMINATIONS[number];

const logSchema = z.object({
  /** Relative to the directory of the outcome file. */
  file: z.string().min(1),
  sha256: z.string().regex(/^[0-9a-f]{64}$/),
  size: z.number().int().nonnegative(),
}).strict();

/** Unknown extra fields are ignored (spec §9); an unknown `termination` is kept and read as an error. */
export const nodeOutcomeSchema = z.object({
  schema: z.literal(NODE_OUTCOME_SCHEMA),
  executionPlanId: z.string(),
  planDigest: z.string(),
  nodeId: z.string(),
  nodeRunId: z.string().nullable().optional(),
  generation: z.number().int().nonnegative(),
  termination: z.string().min(1),
  exitCode: z.number().int().nullable().optional(),
  blockedBy: z.array(z.string()).optional(),
  startedAt: z.string().datetime(),
  finishedAt: z.string().datetime(),
  treeHashAtStart: z.string().optional(),
  treeHashAtEnd: z.string().optional(),
  environment: z.object({ os: z.string().optional(), arch: z.string().optional(), profile: z.string().optional() }).passthrough().optional(),
  stdout: logSchema.optional(),
  stderr: logSchema.optional(),
}).passthrough();
export type NodeOutcome = z.infer<typeof nodeOutcomeSchema>;

export const testPolicySchema = z.object({
  schema: z.literal(TEST_POLICY_SCHEMA),
  resources: z.array(z.object({
    id: z.string().min(1),
    scope: z.enum(['worktree', 'host', 'service']),
    modes: z.array(z.enum(['shared', 'exclusive'])).min(1),
  }).strict()).default([]),
  environments: z.array(z.object({
    profile: z.string().min(1),
    os: z.string().optional(),
    arch: z.string().optional(),
    cloud: z.boolean().default(false),
  }).strict()).default([]),
  cost: z.object({
    default: z.object({
      cpu: z.number().int().positive().default(1),
      ramMb: z.number().int().nonnegative().default(0),
      gpu: z.number().int().nonnegative().default(0),
      expectedMs: z.number().int().positive().default(60_000),
    }).strict().default({}),
    max: z.object({
      cpu: z.number().int().positive().optional(),
      ramMb: z.number().int().nonnegative().optional(),
      gpu: z.number().int().nonnegative().optional(),
    }).strict().default({}),
  }).strict().default({}),
}).strict();
export type TestPolicy = z.infer<typeof testPolicySchema>;
