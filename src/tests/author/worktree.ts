import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { runChild } from '../../bus/child.ts';

const GIT_TIMEOUT_MS = 60_000;

export class WorktreeError extends Error {
  readonly exitCode = 2;
  constructor(message: string) {
    super(message);
    this.name = 'WorktreeError';
  }
}

export async function withDetachedWorktree<T>(
  repoPath: string,
  sha: string,
  operation: (worktreePath: string) => Promise<T>,
): Promise<T> {
  const repository = resolve(repoPath);
  const directory = mkdtempSync(join(tmpdir(), 'augur-before-'));
  let added = false;
  try {
    await git(repository, ['worktree', 'add', '--detach', directory, sha]);
    added = true;
    return await operation(directory);
  } finally {
    if (added) {
      try {
        await git(repository, ['worktree', 'remove', '--force', directory]);
      } catch {
        rmSync(directory, { recursive: true, force: true });
        await git(repository, ['worktree', 'prune']);
      }
    } else {
      rmSync(directory, { recursive: true, force: true });
      // A git stopped halfway leaves its note of the worktree behind.
      await git(repository, ['worktree', 'prune']).catch(() => {});
    }
  }
}

async function git(repoPath: string, args: readonly string[]): Promise<void> {
  const result = await runChild({ command: 'git', args: ['-C', repoPath, ...args], timeoutMs: GIT_TIMEOUT_MS, maxStdout: 1024 * 1024 });
  if (result.startError !== undefined) throw new WorktreeError(`git failed to start: ${result.startError.message}`);
  if (result.timedOut) throw new WorktreeError(`git ${args.join(' ')} did not finish within ${GIT_TIMEOUT_MS / 1000} seconds`);
  if (result.exitCode !== 0) {
    throw new WorktreeError(`git ${args.join(' ')} exited ${result.exitCode ?? 'by signal'}: ${result.stderr.slice(-2000)}`);
  }
}
