// 本物のプロセスと、本物の管で、augur chain の決まりを確かめる。CTest の app.chain_process が起動する。
//   node chain_process.mjs <chain_sample の実行ファイル>
import assert from "node:assert/strict";
import { existsSync, mkdtempSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { join } from "node:path";
import { cancel, check, request, start, whole } from "./chain_client.mjs";

const program = process.argv[2];
const quick = { waitMs: 100 };

// 標準入力を閉じない相手でも、仕事が終わればプロセスは終わる
await check("ends while stdin stays open", async () => {
  const run = start(program);
  run.child.stdin.write(request({ steps: 1 }));
  assert.equal(await run.ended, 0);
  assert.deepEqual([run.lines.length, run.lines[0].type, whole(run.lines).state], [1, "response", "succeeded"]);
  assert.equal(run.errors(), "");
});

await check("keeps working after stdin is closed", async () => {
  const run = start(program);
  run.child.stdin.end(request({ steps: 3, ms: 150 }, quick));
  assert.equal(await run.ended, 0);
  assert.equal(run.lines[0].envelope.chainState, "pending");
  assert.ok(run.lines.slice(1).every((line) => line.type === "push"));
  assert.equal(whole(run.lines).state, "succeeded");
});

await check("cancel stops the work", async () => {
  const run = start(program);
  run.child.stdin.write(request({ steps: 1, ms: 25_000 }, quick));
  await run.until((lines) => lines.length > 0);
  run.child.stdin.write(cancel);
  assert.equal(await run.ended, 0);
  assert.equal(whole(run.lines).state, "cancelled");
});

await check("a request and a cancel that arrive together", async () => {
  const run = start(program);
  run.child.stdin.write(request({ steps: 1, ms: 25_000 }) + cancel);
  assert.equal(await run.ended, 0);
  assert.equal(whole(run.lines).state, "cancelled");
});

// 相手がいなくなったら、書けないことに気づいて仕事を止める。シグナルで落ちない
await check("stops when nobody reads any more", async () => {
  const folder = mkdtempSync(join(tmpdir(), "augur-chain-"));
  try {
    const mark = join(folder, "mark");
    const run = start(program);
    run.child.stdin.write(request({ steps: 200, ms: 50, mark }, quick));
    await run.until((lines) => lines.length > 0);
    run.child.stdout.destroy();
    assert.equal(await run.ended, 0);
    assert.ok(existsSync(mark));
  } finally {
    rmSync(folder, { recursive: true, force: true });
  }
});

await check("refuses a broken request", async () => {
  const run = start(program);
  run.child.stdin.end("{}\n");
  assert.equal(await run.ended, 1);
  assert.deepEqual([run.lines.length, run.lines[0].type, run.lines[0].code], [1, "error", "CHAIN_INVALID_ARGUMENT"]);
});
