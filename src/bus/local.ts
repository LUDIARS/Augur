import { runChild, type SpawnProcess } from './child.ts';
import type { Bus, BusInput, BusOutput } from './types.ts';

/** A runner that prints more than this is stopped. */
export const MAX_RUNNER_OUTPUT = 64 * 1024 * 1024;

export class LocalBus implements Bus {
  readonly name: string;
  private readonly spawnProcess: SpawnProcess | undefined;

  constructor(name = 'local', spawnProcess?: SpawnProcess) {
    this.name = name;
    this.spawnProcess = spawnProcess;
  }

  async exec(input: BusInput): Promise<BusOutput> {
    const [command, ...args] = input.argv;
    if (command === undefined || command === '') {
      return { exitCode: null, stdout: '', stderr: 'bus argv must not be empty', timedOut: false };
    }
    const result = await runChild({
      command,
      args,
      cwd: input.cwd,
      env: Object.fromEntries(Object.entries(input.env).filter(([key]) => !key.startsWith('AUGUR_'))),
      timeoutMs: input.timeoutMs,
      maxStdout: MAX_RUNNER_OUTPUT,
      tree: true,
      ...(this.spawnProcess === undefined ? {} : { spawnProcess: this.spawnProcess }),
    });
    return {
      exitCode: result.exitCode,
      stdout: result.stdout,
      stderr: result.startError === undefined
        ? result.stderr
        : `${result.stderr}${result.stderr ? '\n' : ''}${result.startError.message}`,
      timedOut: result.timedOut,
      ...(result.outputLimit ? { outputLimit: true } : {}),
    };
  }
}
