import { mkdirSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { afterEach, beforeEach, describe, expect, it } from 'vitest';
import { analyzePr, parsePrDiffReview, prReview, reportedCallers } from '../../src/tests/anatomia.ts';

const review = {
  temporary: true,
  diff: { available: true, head: 'a'.repeat(40), files: [], anchors: { added: ['new'], changed: ['b', 'a'], all: ['a', 'b', 'new'] } },
  domain: { targetDomains: [], dualLayer: { unclassifiedAnchors: [] } },
  quality: { changedFunctions: [] },
  architecture: { changedViolations: [] },
};
// a ← c ← d, b ← a, new ← b; d ← e lies beyond two levels of `a`.
const graph: Record<string, string[]> = { a: ['c'], b: ['a'], new: ['b'], c: ['d'], d: ['e'] };
const withinTwo = { a: ['c', 'd'], b: ['a', 'c'], new: ['a', 'b'] };

let directory: string;
let previous: string | undefined;

/** An Anatomia that answers `callers` from the graph and `pr-review` with these extra fields. */
function anatomia(extra: Record<string, unknown>): void {
  mkdirSync(join(directory, 'bin'), { recursive: true });
  writeFileSync(join(directory, 'bin', 'anatomia.mjs'), `
import { appendFileSync } from "node:fs";
const args = process.argv.slice(2);
appendFileSync(${JSON.stringify(join(directory, 'calls.jsonl'))}, JSON.stringify(args) + "\\n");
const graph = ${JSON.stringify(graph)};
const hit = (anchor) => ({ name: anchor, signature: "", filePath: "a.ts", startLine: 1, endLine: 2, anchor, fanIn: (graph[anchor] ?? []).length, fanOut: 0 });
process.stdout.write(JSON.stringify(args[0] === "callers"
  ? { hits: (graph[args[1]] ?? []).map(hit) }
  : ${JSON.stringify({ ...review, ...extra })}));
`);
}
const calls = (): string[][] => readFileSync(join(directory, 'calls.jsonl'), 'utf8').trim().split('\n').map((line) => JSON.parse(line) as string[]);

beforeEach(() => {
  directory = mkdtempSync(join(tmpdir(), 'augur-impact-'));
  previous = process.env.AUGUR_ANATOMIA_DIR;
  process.env.AUGUR_ANATOMIA_DIR = directory;
});
afterEach(() => {
  if (previous === undefined) delete process.env.AUGUR_ANATOMIA_DIR;
  else process.env.AUGUR_ANATOMIA_DIR = previous;
  rmSync(directory, { recursive: true, force: true });
});

describe('pull request impact', () => {
  it('starts Anatomia once when the review lists the callers', async () => {
    anatomia({ impact: { callerDepth: 2, callers: withinTwo } });
    const impact = await analyzePr('.', 'main', 2);
    expect(impact.changedAnchors).toEqual(['a', 'b', 'new']);
    expect(impact.impactedAnchors).toEqual(['c', 'd']);
    expect(calls()).toHaveLength(1);
    expect(calls()[0]!.slice(-4)).toEqual(['--base', 'main', '--caller-depth', '2']);
  });

  it('finds the same impact through callers when Anatomia does not know the option', async () => {
    anatomia({});
    expect((await analyzePr('.', 'main', 2)).impactedAnchors).toEqual(['c', 'd']);
    expect(calls().filter(([command]) => command === 'callers').length).toBeGreaterThan(3);
  });

  it('asks callers only for the changed functions the review leaves out', async () => {
    anatomia({ impact: { callerDepth: 2, callers: { b: withinTwo.b, new: withinTwo.new } } });
    expect((await analyzePr('.', 'main', 2)).impactedAnchors).toEqual(['c', 'd']);
    expect(calls().filter(([command]) => command === 'callers').map(([, symbol]) => symbol)).toEqual(['a', 'c']);
  });

  it('ignores callers listed for another depth or in another shape', () => {
    const read = (impact: unknown) => reportedCallers(parsePrDiffReview({ ...review, impact }), 2).size;
    expect(read({ callerDepth: 2, callers: withinTwo })).toBe(3);
    expect(read({ callerDepth: 1, callers: withinTwo })).toBe(0);
    expect(read({ callerDepth: 2, callers: ['a'] })).toBe(0);
    expect(read('high')).toBe(0);
    expect(read(undefined)).toBe(0);
  });

  it('asks for callers only when a depth is given', async () => {
    anatomia({});
    await prReview('.');
    expect(calls()[0]).not.toContain('--caller-depth');
  });
});
