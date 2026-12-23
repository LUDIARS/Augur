// `augur tests exec-plan | ingest | seal` (spec/interface/execution-plan.md §2). These three report
// failures as JSON on stdout under `--json`, because their caller is Revisor, not a person.
import { readFileSync } from 'node:fs';
import type { TestOperations } from '../../operations/tests.ts';
import { ExecutionContractError, testPolicySchema } from '../../tests/execution/types.ts';
import { EmptyBundleError } from '../../tests/run.ts';
import { runSubjectSchema } from '../../tests/types.ts';
import { flagValue, flagValues, hasFlag, rejectUnknownFlags, UsageError } from '../args.ts';
import { repoPath, type TestCliContext } from './common.ts';

export async function execPlanCommand(context: TestCliContext, operations: TestOperations): Promise<number> {
  rejectUnknownFlags(context.args, [
    '--repo', '--bundle', '--subject', '--policy', '--base-ledger', '--base-config',
    '--changed-anchors', '--changed-paths', '--bus', '--plan-schema', '--json',
  ]);
  return await reporting(context, async () => {
    const bundles = flagValues(context.args, '--bundle');
    if (bundles.length === 0) throw new UsageError('--bundle is required');
    const subjectPath = flagValue(context.args, '--subject');
    if (subjectPath === undefined) throw new UsageError('--subject is required');
    const policyPath = flagValue(context.args, '--policy');
    const baseLedgerPath = flagValue(context.args, '--base-ledger');
    const baseConfigPath = flagValue(context.args, '--base-config');
    const planSchema = flagValue(context.args, '--plan-schema');
    try {
      const plan = await operations.execPlan({
        repoPath: repoPath(context),
        bundles,
        subject: inputFile(subjectPath, 'subject', (raw) => runSubjectSchema.parse(raw)),
        ...(policyPath === undefined ? {} : { policy: inputFile(policyPath, 'policy', (raw) => policyOf(raw)) }),
        ...(baseLedgerPath === undefined ? {} : { baseLedger: jsonLines(baseLedgerPath) }),
        ...(baseConfigPath === undefined ? {} : { baseConfig: inputFile(baseConfigPath, 'base config', (raw) => raw) }),
        ...stringList(context, '--changed-anchors', 'changedAnchors'),
        ...stringList(context, '--changed-paths', 'changedPaths'),
        ...(flagValue(context.args, '--bus') === undefined ? {} : { bus: flagValue(context.args, '--bus')! }),
        ...(planSchema === undefined ? {} : { planSchema: Number(planSchema) }),
      });
      context.io.stdout(`${JSON.stringify(plan, null, 2)}\n`);
      return 0;
    } catch (error) {
      if (!(error instanceof EmptyBundleError)) throw error;
      context.io.stdout(`${JSON.stringify({ empty: true, message: error.message })}\n`);
      return 3;
    }
  });
}

export async function ingestCommand(context: TestCliContext, operations: TestOperations): Promise<number> {
  rejectUnknownFlags(context.args, ['--plan', '--outcome', '--json']);
  return await reporting(context, async () => {
    const planPath = required(context, '--plan');
    const outcomePath = required(context, '--outcome');
    context.io.stdout(`${JSON.stringify(await operations.ingest({ planPath, outcomePath }), null, 2)}\n`);
    return 0;
  });
}

export async function sealCommand(context: TestCliContext, operations: TestOperations): Promise<number> {
  rejectUnknownFlags(context.args, ['--plan', '--outcomes', '--repo', '--json']);
  return await reporting(context, async () => {
    const planPath = required(context, '--plan');
    const outcomesDirectory = required(context, '--outcomes');
    const record = await operations.seal({ planPath, outcomesDirectory, repoPath: repoPath(context) });
    context.io.stdout(`${JSON.stringify(record, null, 2)}\n`);
    return 0;
  });
}

/** Exit 1 for a contract violation or a usage error, 2 for anything unexpected; the code travels in `error.code`. */
async function reporting(context: TestCliContext, command: () => Promise<number>): Promise<number> {
  try {
    return await command();
  } catch (error) {
    const contract = error instanceof ExecutionContractError
      ? error
      : new ExecutionContractError(
        error instanceof UsageError ? 'ledger_invalid' : 'internal',
        error instanceof Error ? error.message : String(error),
      );
    const exitCode = error instanceof UsageError ? 1 : contract.exitCode;
    const code = error instanceof UsageError ? 'usage' : contract.code;
    if (hasFlag(context.args, '--json')) {
      context.io.stdout(`${JSON.stringify({ error: { code, message: contract.message, details: contract.details } })}\n`);
    }
    context.io.stderr(`error: ${code}: ${contract.message}\n`);
    return exitCode;
  }
}

function required(context: TestCliContext, flag: string): string {
  const value = flagValue(context.args, flag);
  if (value === undefined) throw new UsageError(`${flag} is required`);
  return value;
}

function inputFile<T>(path: string, label: string, parse: (raw: unknown) => T): T {
  let raw: unknown;
  try {
    raw = JSON.parse(readFileSync(path, 'utf8')) as unknown;
  } catch (error) {
    throw new UsageError(`cannot read ${label} file ${path}: ${error instanceof Error ? error.message : String(error)}`);
  }
  try {
    return parse(raw);
  } catch (error) {
    if (error instanceof ExecutionContractError) throw error;
    throw new UsageError(`${label} file ${path} is malformed: ${error instanceof Error ? error.message : String(error)}`);
  }
}

function policyOf(raw: unknown) {
  const schema = (raw as { schema?: unknown } | null)?.schema;
  if (typeof schema === 'string' && schema.startsWith('revisor.test-policy/') && schema !== 'revisor.test-policy/1') {
    throw new ExecutionContractError('schema_unsupported', `host policy schema ${schema} is not supported`, { supported: ['revisor.test-policy/1'] });
  }
  return testPolicySchema.parse(raw);
}

/** The base ledger is read leniently: a malformed line only means that record counts as changed. */
function jsonLines(path: string): unknown[] {
  let text: string;
  try {
    text = readFileSync(path, 'utf8');
  } catch (error) {
    throw new UsageError(`cannot read base ledger ${path}: ${error instanceof Error ? error.message : String(error)}`);
  }
  return text.split(/\r?\n/).filter((line) => line.trim() !== '').flatMap((line) => {
    try {
      return [JSON.parse(line) as unknown];
    } catch {
      return [];
    }
  });
}

function stringList<K extends string>(context: TestCliContext, flag: string, key: K): Partial<Record<K, string[]>> {
  const path = flagValue(context.args, flag);
  if (path === undefined) return {};
  const value = inputFile(path, flag.slice(2), (raw) => {
    if (!Array.isArray(raw) || raw.some((item) => typeof item !== 'string')) throw new Error('expected a JSON array of strings');
    return raw as string[];
  });
  return { [key]: value } as Partial<Record<K, string[]>>;
}
