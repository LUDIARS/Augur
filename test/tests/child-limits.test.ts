import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { afterEach, beforeEach, describe, expect, it } from 'vitest';
import { runChild } from '../../src/bus/child.ts';
import { LocalBus } from '../../src/bus/local.ts';
import { runAnatomia } from '../../src/tests/anatomia.ts';
import { exitCodeResults } from '../../src/tests/runners/types.ts';
import { record } from './fixtures.ts';

const node = (script: string) => ({ command: process.execPath, args: ['-e', script] });

let directory: string;
let previous: string | undefined;
beforeEach(() => {
  directory = mkdtempSync(join(tmpdir(), 'augur-child-'));
  previous = process.env.AUGUR_ANATOMIA_DIR;
  process.env.AUGUR_ANATOMIA_DIR = directory;
});
afterEach(() => {
  if (previous === undefined) delete process.env.AUGUR_ANATOMIA_DIR;
  else process.env.AUGUR_ANATOMIA_DIR = previous;
  rmSync(directory, { recursive: true, force: true });
});

describe('child process limits', () => {
  it('stops a child that prints more than it may and keeps what fitted', async () => {
    const result = await runChild({
      ...node('setInterval(() => process.stdout.write("x".repeat(4096)), 1)'), timeoutMs: 20_000, maxStdout: 10_000, tree: true,
    });
    expect(result).toMatchObject({ exitCode: null, outputLimit: true, timedOut: false });
    expect(result.stdout).toBe('x'.repeat(10_000));
  });

  it('keeps only the end of a long standard error', async () => {
    const result = await runChild({
      ...node('process.stderr.write("a".repeat(2 * 1024 * 1024) + "end")'), timeoutMs: 20_000, maxStdout: 100,
    });
    expect(result.exitCode).toBe(0);
    expect(result.stderr).toHaveLength(1024 * 1024);
    expect(result.stderr.endsWith('aend')).toBe(true);
  });

  it('settles after a timeout even when a process left behind keeps the pipes open', async () => {
    const script = `require("node:child_process").spawn(process.execPath, ["-e", "setTimeout(() => {}, 15000)"], { stdio: "inherit", detached: true }).unref();
      setTimeout(() => {}, 15000);`;
    const started = Date.now();
    const result = await runChild({ ...node(script), timeoutMs: 700, maxStdout: 100 });
    expect(result.timedOut).toBe(true);
    expect(Date.now() - started).toBeLessThan(8000);
  }, 20_000);

  it('does not break a character split between two chunks', async () => {
    const script = 'process.stdout.write(Buffer.from([0xe3, 0x81])); setTimeout(() => process.stdout.write(Buffer.from([0x82])), 100)';
    expect((await runChild({ ...node(script), timeoutMs: 20_000, maxStdout: 100 })).stdout).toBe('あ');
  });

  it('reports a runner it stopped or could not start as an error of its own tests', async () => {
    const tests = [record()];
    const invocation = { runner: 'command' as const, argv: [], tests };
    const missing = await new LocalBus().exec({ cwd: directory, argv: [''], env: {}, timeoutMs: 1000 });
    expect(exitCodeResults(invocation, missing)[0]).toMatchObject({ status: 'error', failureMessage: 'bus argv must not be empty' });
    expect(exitCodeResults(invocation, { exitCode: null, stdout: 'x', stderr: '', timedOut: false, outputLimit: true })[0])
      .toMatchObject({ status: 'error', failureMessage: 'runner output exceeded 64 MiB' });
  });

  it('gives up on an Anatomia that does not finish', async () => {
    mkdirSync(join(directory, 'bin'));
    writeFileSync(join(directory, 'bin', 'anatomia.mjs'), 'setTimeout(() => {}, 15000);');
    await expect(runAnatomia(['callers'], 500)).rejects.toThrow('Anatomia timed out after 500ms');
  });
});
