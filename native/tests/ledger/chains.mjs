// augur chain の test.run と test.execution.plan を、本物の augur と小さなリポで確かめる
// (spec/interface/test-operations.md の受け入れケース)。CTest の ledger.chains が起動する。
//   node native/tests/ledger/chains.mjs <augur の実行ファイル>
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { existsSync, readFileSync, rmSync } from "node:fs";
import { join, resolve } from "node:path";
import { augurRoot, record, Sandbox } from "../../parity/lib/sandbox.mjs";
import { cancel, check, outline, request, start, whole } from "../app/chain_client.mjs";

const augur = resolve(process.argv[2]);
const node = process.execPath;
const command = (name, argv, extra = {}) => record({
  name, file: "test/command.txt", runner: "command", command: argv,
  domains: { business: [name], program: ["p"] }, anchors: [`anchor-${name}`], passStreak: 0, runs: 0, ...extra,
});
const script = (text) => [node, "-e", text];

async function inBox(options, body) {
  const box = new Sandbox();
  try {
    await body(box, box.repository(options));
  } finally {
    rmSync(box.root, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
  }
}
const open = (box, operation) => start(augur, ["chain", operation], { cwd: box.repo, env: box.env });
async function call(box, operation, fields, ctx) {
  const run = open(box, operation);
  run.child.stdin.write(request({ repo: box.repo, ...fields }, ctx));
  const code = await run.ended;
  return { code, lines: run.lines, errors: run.errors(), ...(run.lines[0]?.envelope ? whole(run.lines) : {}) };
}
const ledger = (box) => readFileSync(join(box.repo, ".augur", "tests.jsonl"), "utf8").trim().split("\n").map((line) => JSON.parse(line));

const passing = command("passes", script(""));
const failing = command("fails", script("console.error('wrong answer'); process.exit(1)"));

await check("test.run reports each call, stores the record and updates the ledger", () => inBox({ records: [passing, failing] }, async (box, head) => {
  const ran = await call(box, "test.run", { bundle: "all", head });
  assert.equal(ran.code, 0, ran.errors);
  assert.equal(ran.state, "succeeded"); // 試験が落ちても、仕事は成功
  const { runId, ...data } = ran.data;
  assert.deepEqual(data, { status: "failed", total: 2, passed: 1, failed: 1, skipped: 0, error: 0, cached: false });
  assert.deepEqual(outline(ran.units), {
    "test-run": "succeeded", select: "succeeded", execute: "succeeded", record: "succeeded", registry: "succeeded",
    "call/command-1": "succeeded", "call/command-2": "succeeded",
  });
  assert.deepEqual(ran.units["1.1"].result, { tests: 2, reason: "all", cachedRun: null });
  assert.deepEqual(ran.units["1.2"].result, { calls: 2 });
  assert.equal(ran.units["1.3"].result.runId, runId);
  assert.deepEqual(ran.units["1.3"].result.failures.map((failure) => [failure.testId, failure.message.trim()]), [[failing.id, "wrong answer"]]);
  assert.deepEqual(ledger(box).map((test) => test.runs), [1, 1]);

  const again = await call(box, "test.run", { bundle: "all", cached: true });
  assert.equal(again.data.cached, true);
  assert.equal(again.units["1.1"].result.cachedRun, again.data.runId);
  assert.equal(again.units["1.2"], undefined);
}));

await check("a runner that cannot start does not stop the others", () => inBox({ records: [
  command("a", script("")), command("b", ["augur-no-such-program"]), command("c", script("")),
] }, async (box) => {
  const ran = await call(box, "test.run", { bundle: "all", forRevisor: true });
  assert.equal(ran.state, "succeeded");
  assert.deepEqual([ran.data.status, ran.data.passed, ran.data.failed], ["failed", 2, 1]); // 数え方は tests run と同じ
  assert.deepEqual(Object.values(outline(ran.units)).filter((state) => state !== "succeeded"), ["runner-unavailable"]);
  assert.ok(!Object.values(ran.units).some((row) => row.name === "registry"));
  assert.deepEqual(ledger(box).map((test) => test.runs), [0, 0, 0]);
}));

await check("the answer is pending while a slow test runs, and cancel stops the test itself", () => inBox({ records: [
  command("a", script("")),
  command("b", script("const fs = require('node:fs'); fs.writeFileSync('started', ''); setTimeout(() => fs.writeFileSync('finished', ''), 6000)")),
] }, async (box) => {
  const [quick, slow] = ledger(box);
  const order = quick.name === "a" ? ["command-1", "command-2"] : ["command-2", "command-1"];
  const run = open(box, "test.run");
  run.child.stdin.write(request({ repo: box.repo, bundle: "all" }, { waitMs: 300 }));
  while (!existsSync(join(box.repo, "started"))) await new Promise((done) => setTimeout(done, 20));
  await run.until((lines) => lines.length > 0);
  assert.equal(run.lines[0].envelope.chainState, "pending");
  run.child.stdin.write(cancel);
  assert.equal(await run.ended, 0);
  const seen = whole(run.lines);
  assert.equal(seen.state, "cancelled");
  const states = outline(seen.units);
  assert.equal(states[`call/${order[1]}`], "cancelled");
  assert.deepEqual([states.record, states.registry], ["skipped", "skipped"]);
  await new Promise((done) => setTimeout(done, 6500));
  assert.ok(!existsSync(join(box.repo, "finished")), `the test went on: ${slow.name}`);
}));

await check("an empty bundle fails, except for Revisor", () => inBox({ records: [passing] }, async (box) => {
  const ran = await call(box, "test.run", { bundle: "domain:nothing" });
  assert.deepEqual([ran.code, ran.state, ran.units["1.1"].error.kind, ran.units["1"].error.kind], [0, "failed", "bundle-empty", "child-failed"]);
  assert.match(ran.errors, /test bundle is empty/);
  const revisor = await call(box, "test.run", { bundle: "domain:nothing", forRevisor: true });
  assert.deepEqual([revisor.state, revisor.data.status, revisor.data.total, revisor.data.runId], ["succeeded", "empty", 0, null]);
}));

await check("the pr bundle shows Anatomia as its own unit", () => inBox({ records: [passing] }, async (box) => {
  const missing = await call(box, "test.run", { bundle: "pr" });
  assert.deepEqual([missing.units["1.1.1"].name, missing.units["1.1.1"].error.kind, missing.units["1.1"].error.kind], ["impact", "anatomia-unavailable", "child-failed"]);
  const review = JSON.parse(readFileSync(join(augurRoot, "test", "tests", "fixtures", "anatomia", "pr-review.json"), "utf8"));
  review.diff.anchors = { ...review.diff.anchors, added: [], changed: ["anchor-passes"], all: ["anchor-passes"] };
  review.impact = { callerDepth: 2, callers: { "anchor-passes": ["x"] } };
  box.anatomia({ "pr-review": review });
  const ran = await call(box, "test.run", { bundle: "pr" });
  assert.equal(ran.state, "succeeded", ran.errors);
  assert.deepEqual(ran.units["1.1.1"].result, { changed: 1, impacted: 1 });
}));

await check("requests are refused before anything starts", () => inBox({ records: [passing] }, async (box) => {
  const code = async (fields) => {
    const refused = await call(box, "test.run", fields);
    assert.equal(refused.code, 1);
    assert.equal(refused.lines.length, 1);
    return refused.lines[0].code;
  };
  assert.equal(await code({ bundle: "all", head: "0".repeat(40) }), "AUGUR_HEAD_MISMATCH");
  assert.equal(await code({ bundle: "nonsense" }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code({ bundle: "all", typo: 1 }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code({ bundle: "all", repo: box.data }), "AUGUR_REPOSITORY_INVALID");
  assert.deepEqual(ledger(box).map((test) => test.runs), [0]);
}));

await check("test.execution.plan returns the plan of exec-plan", () => inBox({ records: [passing, failing] }, async (box, head) => {
  const subject = { prHeadSha: head, baseSha: head, treeHash: "a".repeat(40) };
  const planned = await call(box, "test.execution.plan", { bundles: ["all"], subject });
  assert.equal(planned.state, "succeeded", planned.errors);
  assert.deepEqual(outline(planned.units), { "execution-plan": "succeeded", select: "succeeded", order: "succeeded" });
  const plan = JSON.parse(planned.data.plan);
  assert.equal(plan.planDigest, planned.data.planDigest);
  assert.equal(plan.nodes.length, 2);
  const cli = spawnSync(augur, ["tests", "exec-plan", "--bundle", "all", "--subject", box.write("subject.json", subject), "--json"], { cwd: box.repo, env: box.env, encoding: "utf8" });
  assert.equal(JSON.parse(cli.stdout).planDigest, plan.planDigest);

  const out = join(box.root, "plan.json");
  const written = await call(box, "test.execution.plan", { bundles: ["all"], subject, out });
  assert.deepEqual([written.data.planFile, written.data.plan], [out, undefined]);
  assert.equal(JSON.parse(readFileSync(out, "utf8")).planDigest, plan.planDigest);

  const empty = await call(box, "test.execution.plan", { bundles: ["domain:nothing"], subject });
  assert.deepEqual([empty.state, empty.units["1.1"].error.kind, empty.units["1.2"].status], ["failed", "bundle-empty", "skipped"]);
}));

await check("a cycle of requirements is the plan's own failure", () => inBox({ version: 2, records: [
  { ...passing, requires: [failing.id] }, { ...failing, requires: [passing.id] },
] }, async (box, head) => {
  const planned = await call(box, "test.execution.plan", { bundles: ["all"], subject: { prHeadSha: head, baseSha: head, treeHash: "a".repeat(40) } });
  // 台帳の検査が先に見つければ拒否、そうでなければ order の失敗
  if (planned.lines[0].type === "error") assert.equal(planned.lines[0].code, "AUGUR_REPOSITORY_INVALID");
  else assert.equal(planned.units["1.2"].error.kind, "plan-cycle");
}));
