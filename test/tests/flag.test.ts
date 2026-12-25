import { createServer, type RequestListener } from 'node:http';
import { mkdtempSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import type { AddressInfo } from 'node:net';
import { afterEach, describe, expect, it } from 'vitest';
import { runTestsCommand } from '../../src/cli/tests/index.ts';
import { createTestOperations } from '../../src/operations/tests.ts';
import { flagRun } from '../../src/tests/flag.ts';
import { JsonlRunStore } from '../../src/tests/run-store.ts';
import { augurConfig, makeRepository, runRecord } from './fixtures.ts';

const openServers: ReturnType<typeof createServer>[] = [];
afterEach(async () => {
  await Promise.all(openServers.splice(0).map(async (server) => await new Promise<void>((resolve) => server.close(() => resolve()))));
});

describe('Revisor verification flag client', () => {
  it('maps a non-JSON route 404 to not_supported and exit 0', async () => {
    const result = await flagCase((_request, response) => {
      response.writeHead(404, { 'content-type': 'text/plain' });
      response.end('Not Found');
    });
    expect(result.exit).toBe(0);
    expect(result.output).toMatchObject({ outcome: 'not_supported' });
  });

  it('maps JSON not_found 404 to rejected and exit 1', async () => {
    const result = await flagCase((_request, response) => {
      response.writeHead(404, { 'content-type': 'application/json' });
      response.end(JSON.stringify({ error: { code: 'not_found', message: 'PR not found' } }));
    });
    expect(result.exit).toBe(1);
    expect(result.output).toMatchObject({ outcome: 'rejected' });
  });

  it('maps a head mismatch 409 to rejected and exit 1', async () => {
    const result = await flagCase((_request, response) => {
      response.writeHead(409, { 'content-type': 'application/json' });
      response.end(JSON.stringify({ error: { code: 'head_mismatch' }, headSha: 'b'.repeat(40) }));
    });
    expect(result.exit).toBe(1);
    expect(result.output).toMatchObject({ outcome: 'rejected' });
  });

  it('sends the workflow token to the /v1 endpoint', async () => {
    const seen: unknown[] = [];
    const result = await flagCase((request, response) => {
      seen.push([request.method, request.url, request.headers.authorization]);
      response.end('{}');
    });
    expect(result.output).toMatchObject({ outcome: 'ok' });
    expect(seen).toEqual([['POST', '/v1/local-prs/local-pr-id/verification', 'Bearer revisor-token']]);
  });

  it('says it could not record, sends nothing and exits 0 without a token', async () => {
    let requests = 0;
    const server = await listen((_request, response) => { requests += 1; response.end('{}'); });
    const setup = await operationsFor(server.url, true, '  ');
    const result = await invokeFlag(setup.operations, setup.runId);
    expect(result).toMatchObject({ exit: 0, output: { outcome: 'not_supported', detail: 'not recorded in Revisor: AUGUR_REVISOR_TOKEN is not set' } });
    expect(requests).toBe(0);
  });

  it('does not repeat a token that cannot be sent', async () => {
    const run = runRecord({ verdict: { decision: 'accept', by: 'neco', at: '2026-08-23T00:01:00.000Z' } });
    const flag = await flagRun(run, 'id', { baseUrl: 'http://127.0.0.1:9', token: 'se\ncret' });
    expect(flag).toMatchObject({ outcome: 'error', detail: expect.stringContaining('cannot have') });
    expect(JSON.stringify(flag)).not.toContain('cret');
  });

  it('never sends the token to another machine', async () => {
    const run = runRecord({ verdict: { decision: 'accept', by: 'neco', at: '2026-08-23T00:01:00.000Z' } });
    const urls: string[] = [];
    const request = (async (url: string) => { urls.push(url); return new Response('{}'); }) as unknown as typeof fetch;
    for (const baseUrl of ['http://revisor.example', 'http://127.0.0.1.example:4240', 'http://10.0.0.2:4240', 'http://localhost@evil.example']) {
      expect(await flagRun(run, 'id', { baseUrl, token: 'secret', fetch: request })).toMatchObject({ outcome: 'error', detail: expect.stringContaining('only to this machine') });
    }
    expect(urls).toEqual([]);
    for (const baseUrl of ['http://localhost:4240/', 'http://127.0.0.2:4240', 'http://[::1]:4240']) {
      expect(await flagRun(run, 'id', { baseUrl, token: 'secret', fetch: request })).toMatchObject({ outcome: 'ok' });
    }
  });

  it('exits 1 without sending when the verdict is missing', async () => {
    let requests = 0;
    const server = await listen((_request, response) => {
      requests += 1;
      response.end('{}');
    });
    const setup = await operationsFor(server.url, false);
    const result = await invokeFlag(setup.operations, setup.runId);
    expect(result.exit).toBe(1);
    expect(requests).toBe(0);
  });
});

async function flagCase(handler: RequestListener): Promise<{ exit: number; output: Record<string, unknown> }> {
  const server = await listen(handler);
  const setup = await operationsFor(server.url, true);
  return await invokeFlag(setup.operations, setup.runId);
}

async function operationsFor(baseUrl: string, withVerdict: boolean, token = 'revisor-token') {
  const root = mkdtempSync(join(tmpdir(), 'augur-flag-'));
  const repo = join(root, 'repo');
  makeRepository(repo);
  // The fixture run is dated 2026-08-23. This suite is about the flag client, not retention, so keep the run
  // regardless of today's date (with 30 days it expired on 2026-11-21 and every flag case read "run not found").
  const store = new JsonlRunStore(join(root, 'runs.jsonl'), { retentionDays: 36_500, maxRunsPerRepository: 20 });
  const run = runRecord({
    repoPath: repo,
    ...(withVerdict ? { verdict: { decision: 'accept' as const, by: 'session:test', at: '2026-08-23T00:01:00.000Z' } } : {}),
  });
  await store.put(run);
  return {
    runId: run.runId,
    operations: createTestOperations({ config: augurConfig(root, repo), store, flag: { baseUrl, token } }),
  };
}

async function invokeFlag(operations: ReturnType<typeof createTestOperations>, runId: string) {
  let stdout = '';
  let stderr = '';
  const exit = await runTestsCommand(['flag', runId, '--pr', 'local-pr-id', '--json'], {
    cwd: process.cwd(),
    stdout: (text) => { stdout += text; },
    stderr: (text) => { stderr += text; },
    readStdin: () => '',
  }, operations);
  return { exit, output: stdout === '' ? { stderr } : JSON.parse(stdout) as Record<string, unknown> };
}

async function listen(handler: RequestListener): Promise<{ url: string }> {
  const server = createServer(handler);
  openServers.push(server);
  await new Promise<void>((resolve) => server.listen(0, '127.0.0.1', resolve));
  const address = server.address() as AddressInfo;
  return { url: `http://127.0.0.1:${address.port}` };
}
