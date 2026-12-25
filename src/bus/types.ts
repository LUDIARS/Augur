export interface BusOutput {
  exitCode: number | null;
  stdout: string;
  stderr: string;
  timedOut: boolean;
  /** The runner printed more than Augur accepts and was stopped. */
  outputLimit?: boolean;
}

export interface BusInput {
  cwd: string;
  argv: string[];
  env: Record<string, string>;
  timeoutMs: number;
}

export interface Bus {
  name: string;
  /** Never rejects: a runner that cannot be started is a result too, so the others keep theirs. */
  exec(input: BusInput): Promise<BusOutput>;
}
