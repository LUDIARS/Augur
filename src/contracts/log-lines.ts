import { createReadStream, existsSync, readdirSync, statSync } from 'node:fs';
import { join } from 'node:path';

const READ_CHUNK_BYTES = 64 * 1024;
export const MAX_LOG_LINE_LENGTH = 8 * 1024 * 1024;
/** A file's modification time may lag the clock that stamped its last line. */
const WRITE_TIME_SLACK_MS = 60_000;

export function isLogsDirectory(logsDir: string): boolean {
  return existsSync(logsDir) && statSync(logsDir).isDirectory();
}

/**
 * Sorted files preserve deterministic input-order ties. Missing logs mean no
 * evidence, but a read failure must reject the report rather than hide evidence.
 * A file last written before `since` cannot hold a line of that window, so it is
 * not opened: yesterday's logs must not decide how long today's report takes.
 * @implements SPEC-CONTRACT-LOG-STREAMING
 */
export async function* readWeaverLogLines(logsDir: string, since?: string): AsyncGenerator<string> {
  if (!isLogsDirectory(logsDir)) return;
  const oldest = since === undefined ? undefined : Date.parse(since) - WRITE_TIME_SLACK_MS;
  const files = readdirSync(logsDir, { withFileTypes: true })
    .filter((entry) => entry.isFile() && entry.name.endsWith('.jsonl'))
    .map((entry) => entry.name)
    .sort();
  for (const name of files) {
    const path = join(logsDir, name);
    if (oldest !== undefined && statSync(path).mtimeMs < oldest) continue;
    yield* readLogFileLines(path);
  }
}

/** @implements SPEC-CONTRACT-LOG-STREAMING */
async function* readLogFileLines(path: string): AsyncGenerator<string> {
  // The stream decoder retains incomplete UTF-8 characters across byte chunks.
  const stream = createReadStream(path, { encoding: 'utf8', highWaterMark: READ_CHUNK_BYTES });
  const fragments: string[] = [];
  let length = 0;
  try {
    for await (const chunk of stream) {
      const text = chunk as string;
      let start = 0;
      while (start < text.length) {
        const newline = text.indexOf('\n', start);
        const end = newline === -1 ? text.length : newline;
        length += end - start;
        if (length > MAX_LOG_LINE_LENGTH) {
          throw new Error(`contract log line exceeds ${MAX_LOG_LINE_LENGTH} UTF-16 code units: ${path}`);
        }
        fragments.push(text.slice(start, end));
        if (newline === -1) break;
        const line = fragments.join('');
        fragments.length = 0;
        length = 0;
        if (line.trim() !== '') yield line;
        start = newline + 1;
      }
    }
    const lastLine = fragments.join('');
    if (lastLine.trim() !== '') yield lastLine;
  } finally {
    // Also covers consumer early-return and errors in downstream normalization.
    stream.destroy();
  }
}
