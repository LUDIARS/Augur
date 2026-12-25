import { spawn, type ChildProcess } from 'node:child_process';

export type SpawnProcess = typeof spawn;

export interface ChildSpec {
  command: string;
  args: readonly string[];
  cwd?: string;
  env?: NodeJS.ProcessEnv;
  timeoutMs: number;
  /** More standard output than this many bytes stops the child. */
  maxStdout: number;
  /** Runs the child in a group of its own, so that stopping it stops what it started too. */
  tree?: boolean;
  spawnProcess?: SpawnProcess;
}

export interface ChildResult {
  exitCode: number | null;
  stdout: string;
  /** The last MiB. */
  stderr: string;
  /** Set when the child never started. */
  startError?: Error;
  timedOut: boolean;
  /** Standard output passed `maxStdout`; `stdout` holds what fitted. */
  outputLimit: boolean;
}

const MAX_STDERR = 1024 * 1024;
/** How long a stopped child may keep its pipes open, for example through a process it left behind. */
const CLOSE_GRACE_MS = 2000;

/** Runs one program without a shell. Always settles: a failure is in the result, never thrown. */
export async function runChild(spec: ChildSpec): Promise<ChildResult> {
  return await new Promise((resolve) => {
    const stdout: Buffer[] = [];
    let stdoutBytes = 0;
    let stderr = Buffer.alloc(0);
    let startError: Error | undefined;
    let timedOut = false;
    let outputLimit = false;
    const finish = (exitCode: number | null): void => resolve({
      exitCode,
      stdout: Buffer.concat(stdout).toString('utf8'),
      stderr: stderr.toString('utf8'),
      ...(startError === undefined ? {} : { startError }),
      timedOut,
      outputLimit,
    });

    let child: ChildProcess;
    try {
      child = (spec.spawnProcess ?? spawn)(spec.command, [...spec.args], {
        ...(spec.cwd === undefined ? {} : { cwd: spec.cwd }),
        ...(spec.env === undefined ? {} : { env: spec.env }),
        shell: false,
        windowsHide: true,
        detached: spec.tree === true && process.platform !== 'win32',
      });
    } catch (error) {
      startError = error instanceof Error ? error : new Error(String(error));
      finish(null);
      return;
    }

    let grace: NodeJS.Timeout | undefined;
    const stop = (): void => {
      if (grace !== undefined) return;
      if (spec.tree === true) killTree(child);
      else child.kill('SIGKILL');
      grace = setTimeout(() => {
        child.stdout?.destroy();
        child.stderr?.destroy();
      }, CLOSE_GRACE_MS);
    };
    child.stdout?.on('data', (chunk: Buffer | string) => {
      if (outputLimit) return;
      const bytes = Buffer.from(chunk as Buffer);
      const room = spec.maxStdout - stdoutBytes;
      stdout.push(bytes.length > room ? bytes.subarray(0, room) : bytes);
      stdoutBytes += bytes.length;
      if (bytes.length > room) {
        outputLimit = true;
        stop();
      }
    });
    child.stderr?.on('data', (chunk: Buffer | string) => {
      stderr = Buffer.concat([stderr, Buffer.from(chunk as Buffer)]);
      if (stderr.length > MAX_STDERR) stderr = Buffer.from(stderr.subarray(stderr.length - MAX_STDERR));
    });
    child.once('error', (error) => { startError ??= error; });
    const timer = setTimeout(() => {
      timedOut = !outputLimit;
      stop();
    }, spec.timeoutMs);
    child.once('close', (exitCode) => {
      clearTimeout(timer);
      clearTimeout(grace);
      finish(exitCode);
    });
  });
}

function killTree(child: ChildProcess): void {
  if (child.pid === undefined) return;
  if (process.platform === 'win32') {
    spawn('taskkill', ['/pid', String(child.pid), '/t', '/f'], { shell: false, windowsHide: true });
    return;
  }
  try {
    process.kill(-child.pid, 'SIGKILL');
  } catch {
    child.kill('SIGKILL');
  }
}
