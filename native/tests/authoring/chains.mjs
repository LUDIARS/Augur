// augur chain の test.plan.create と test.author.run を、本物の augur と、Anatomia・Elegantia・
// Claude の身代わりで確かめる (spec/interface/test-operations.md の受け入れケース)。
// CTest の authoring.chains が起動する。
//   node native/tests/authoring/chains.mjs <augur の実行ファイル>
import assert from "node:assert/strict";
import { chmodSync, existsSync, readdirSync, readFileSync, rmSync } from "node:fs";
import { createServer } from "node:http";
import { join, resolve } from "node:path";
import { augurRoot, Sandbox, testId } from "../../parity/lib/sandbox.mjs";
import { cancel, check, outline, request, start, whole } from "../app/chain_client.mjs";

const augur = resolve(process.argv[2]);
const wait = (ms) => new Promise((done) => setTimeout(done, ms));
const PLAN = "plan_0123456789ABCDEFGHJKMNPQRS";

function analysis({ unclassified = [] } = {}) {
  const changed = [{ anchor: "b1", name: "calculate", line: 10, signature: "function calculate(value: number): number" }];
  return {
    temporary: true,
    diff: { available: true, head: "a".repeat(40), files: [{ path: "src/example.ts", status: "modified", added: [], changed, removed: [] }], anchors: { added: [], changed: ["b1"], all: ["b1"] } },
    domain: { targetDomains: [{ name: "feature", changedAnchors: ["b1"] }], dualLayer: { unclassifiedAnchors: unclassified } },
    quality: { changedFunctions: [{ anchor: "b1", cyclomatic: 1, fanIn: 1, fanOut: 0 }] },
    architecture: { changedViolations: [] },
  };
}
const hit = { name: "calculate", signature: "function calculate(): void", filePath: "src/example.ts", startLine: 10, endLine: 12, anchor: "b1", fanIn: 0, fanOut: 0 };
const answers = {
  "domains program": { modules: [{ moduleId: "src", layer: "domain-logic", files: ["src/example.ts", "src/server.ts"] }], totals: { unclassifiedModules: 0 } },
  "pr-review": { ...analysis(), impact: { callerDepth: 2, callers: { b1: ["c1", "c2"] } } },
  callers: { hits: [] }, find: { hits: [hit] }, where: { landings: [] }, entrypoints: { entries: [] },
};

async function inBox(body, options = {}) {
  const box = new Sandbox();
  try {
    box.repository(options);
    await body(box);
  } finally {
    rmSync(box.root, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
  }
}
const open = (box, operation, fields, ctx) => {
  const running = start(augur, ["chain", operation], { cwd: box.repo, env: box.env });
  running.child.stdin.write(request({ repo: box.repo, ...fields }, ctx));
  return running;
};
async function call(box, operation, fields, ctx) {
  const running = open(box, operation, fields, ctx);
  const code = await running.ended;
  return { code, lines: running.lines, errors: running.errors(), ...(running.lines[0]?.envelope ? whole(running.lines) : {}) };
}
const plans = (box) => (existsSync(join(box.data, "test-plans")) ? readdirSync(join(box.data, "test-plans")) : []);
const storedPlan = (box, { data }) => JSON.parse(box.read(`data/test-plans/${data.planId}.json`)).plan;

await check("test.plan.create asks Anatomia once and stores the plan", () => inBox(async (box) => {
  box.anatomia(answers);
  const made = await call(box, "test.plan.create", { source: "analyze" });
  assert.equal(made.state, "succeeded", made.errors);
  assert.deepEqual(outline(made.units), { "test-plan": "succeeded", source: "succeeded", impact: "succeeded", guardrails: "succeeded", targets: "succeeded", store: "succeeded" });
  assert.deepEqual(made.units["1.1"].result, { kind: "analyze", changed: 1, impacted: 2 });
  assert.deepEqual(made.units["1.2"].result, { webApi: false, guardrails: 0, diagnostics: [] });
  assert.deepEqual([made.data.status, made.data.targets], ["ready", 1]);
  assert.deepEqual(made.units["1.3"].result.targets.map(({ key, kind, domain }) => [key, kind, domain]), [["assurance:b1", "assurance", "domain-logic:src"]]);
  assert.deepEqual(storedPlan(box, made).targets.map((target) => target.key), ["assurance:b1"]);
  assert.equal(box.read("Anatomia/calls.jsonl").split("\n").filter((line) => line.includes("pr-review")).length, 1);

  // 渡した分析から。置き場の決まらない関数があれば、対象は作らない
  const file = box.write("analysis.json", analysis({ unclassified: ["b1"] }));
  const blocked = await call(box, "test.plan.create", { source: "analysis", file, impact: false });
  assert.deepEqual([blocked.state, blocked.data.status, blocked.data.targets], ["succeeded", "blocked_by_domain", 0], blocked.errors);
}));

await check("an incident becomes a regression target", () => inBox(async (box) => {
  box.anatomia(answers);
  const file = box.write("incident.jsonl", `${JSON.stringify({ marker: "calculate", site: "src/example.ts:10" })}\n`);
  const made = await call(box, "test.plan.create", { source: "incident", file });
  assert.equal(made.state, "succeeded", made.errors);
  assert.deepEqual([made.units["1.1"].result.kind, made.units["1.3"].result.targets.map((target) => target.kind)], ["incident", ["regression"]]);
}));

await check("what could not be read is told apart, and nothing is stored", () => inBox(async (box) => {
  const kinds = async (fields) => {
    const made = await call(box, "test.plan.create", fields);
    assert.deepEqual([made.state, made.units["1.4"].status], ["failed", "skipped"]);
    return [made.units["1.1.1"].error?.kind, made.units["1.1"].error.kind];
  };
  assert.deepEqual(await kinds({ source: "analyze" }), ["anatomia-unavailable", "child-failed"]);
  box.anatomia(answers);
  assert.deepEqual(await kinds({ source: "analysis", file: join(box.root, "none.json") }), [undefined, "input-invalid"]);
  box.anatomia({ ...answers, "pr-review": { odd: true } });
  assert.deepEqual(await kinds({ source: "analyze" }), ["anatomia-bad-output", "child-failed"]);
  assert.deepEqual(plans(box), []);
  const code = async (operation, fields) => (await call(box, operation, fields)).lines[0].code;
  assert.equal(await code("test.plan.create", { source: "incident" }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code("test.plan.create", { source: "analyze", file: "x" }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code("test.plan.create", { source: "analyze", repo: box.data }), "AUGUR_REPOSITORY_INVALID");
  assert.equal(await code("test.author.run", { plan: "nope", author: "session" }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code("test.author.run", { plan: PLAN, author: "session", before: "HEAD~1" }), "AUGUR_INVALID_ARGUMENT");
}));

await check("Elegantia away leaves the default guardrail", () => inBox(async (box) => {
  const route = { id: "r-1", classes: ["http-route"], symbol: { anchor: "r-1", name: "health", path: "src/server.ts", line: 1 }, reasons: ["GET /v1/health → health() in src/server.ts"] };
  box.anatomia({ ...answers, entrypoints: { entries: [route] } });
  const server = createServer(() => {});
  await new Promise((done) => server.listen(0, "127.0.0.1", done));
  const { port } = server.address();
  await new Promise((done) => server.close(done)); // だれも待っていない番号
  box.write("Elegantia/excubitor.catalog.yaml", `services:\n  - code: elegantia\n    port: ${port}\n`);
  const made = await call(box, "test.plan.create", { source: "analyze" });
  assert.equal(made.state, "succeeded", made.errors);
  assert.deepEqual(made.units["1.2"].error, { kind: "catalog-unreachable", retryable: true });
  assert.ok(storedPlan(box, made).targets.some((target) => target.kind === "guardrail"));
}));

await check("cancel stops Anatomia", () => inBox(async (box) => {
  box.anatomia(answers);
  box.write("Anatomia/bin/anatomia.mjs", `import { writeFileSync } from "node:fs";
writeFileSync(${JSON.stringify(join(box.root, "started"))}, "");
setTimeout(() => writeFileSync(${JSON.stringify(join(box.root, "finished"))}, ""), 4000);\n`);
  const running = open(box, "test.plan.create", { source: "analyze" }, { waitMs: 200 });
  while (!existsSync(join(box.root, "started"))) await wait(20);
  running.child.stdin.write(cancel);
  assert.equal(await running.ended, 0);
  const seen = whole(running.lines);
  assert.deepEqual([seen.state, outline(seen.units).impact, outline(seen.units).store], ["cancelled", "cancelled", "skipped"]);
  await wait(4500);
  assert.ok(!existsSync(join(box.root, "finished")));
}));

// ---- 時間の計測
const route = (name, path, reason = `GET ${path} → ${name}()`) => ({ id: name, classes: ["http-route"], symbol: { anchor: name, name, path: "src/server.ts", line: 1 }, reasons: [reason] });
async function serving(answer, body) {
  const asked = [];
  const server = createServer((incoming, response) => { asked.push(incoming.url); void answer(incoming.url, response); });
  await new Promise((done) => server.listen(0, "127.0.0.1", done));
  try {
    await inBox(async (box) => {
      box.write("repo/excubitor.catalog.yaml", `services:\n  - code: example\n    port: ${server.address().port}\n`);
      await body(box, asked);
    });
  } finally {
    await new Promise((done) => { server.close(done); server.closeAllConnections(); });
  }
}

await check("service.latency.measure reports each route in microseconds", () => serving((url, response) => {
  response.statusCode = url === "/broken" ? 500 : url === "/closed" ? 401 : 200;
  response.end("{}");
}, async (box) => {
  box.anatomia({ entrypoints: { entries: [route("a", "/fast"), route("b", "/broken"), route("c", "/closed"), route("d", "/items/:id")] } });
  const measured = await call(box, "service.latency.measure", { repo: undefined, iterations: 3 });
  assert.equal(measured.state, "succeeded", measured.errors);
  assert.deepEqual(measured.data, { passed: 1, failed: 0, skipped: 2, error: 1 });
  assert.deepEqual([measured.units["1.1"].result, measured.units["1.1.1"].result, measured.units["1.2"].result], [{ probes: 3, skipped: 1 }, { entries: 4 }, { measured: 1 }]);
  const probes = Object.fromEntries(Object.values(measured.units).filter((row) => row.name === "probe").map((row) => [row.result.path, row.result]));
  assert.ok(Number.isInteger(probes["/fast"].p95Us) && probes["/fast"].p95Us > 0 && probes["/fast"].maxUs >= probes["/fast"].p95Us);
  assert.deepEqual([probes["/fast"].status, probes["/fast"].samples, probes["/fast"].reason], ["passed", 3, null]);
  assert.deepEqual([probes["/broken"].status, probes["/broken"].p95Us, probes["/closed"].status], ["error", null, "skipped"]);

  const other = await call(box, "service.latency.measure", { service: "nobody" });
  assert.deepEqual([other.state, other.units["1.1"].error.kind, other.units["1.3"].status], ["failed", "service-not-found", "skipped"]);
  const zero = await call(box, "service.latency.measure", { iterations: 0 });
  assert.equal(zero.lines[0].code, "AUGUR_INVALID_ARGUMENT");
}));

await check("cancel stops a measurement that waits for the service", () => serving(() => {}, async (box, asked) => {
  box.anatomia({ entrypoints: { entries: [route("a", "/slow"), route("b", "/later")] } });
  const running = open(box, "service.latency.measure", { requestTimeoutMs: 60000 }, { waitMs: 100 });
  while (asked.length === 0) await wait(20);
  const at = Date.now();
  running.child.stdin.write(cancel);
  assert.equal(await running.ended, 0);
  assert.ok(Date.now() - at < 5000);
  assert.deepEqual([whole(running.lines).state, asked], ["cancelled", ["/slow"]]);
}));

// ---- 作成
const title = (name) => `Regression: ${name}`;
const planned = (name, extra = {}) => ({
  key: `regression:${name}`, kind: "regression", priority: "medium", domains: { business: ["feature"], program: ["domain-logic:src"] },
  anchors: [name], impacted: [], file: `test/${name}.test.ts`, runner: "vitest", runtime: false,
  brief: { title: title(name), purpose: "Prove it.", subject: { symbol: name, file: "src/example.ts", line: 1 }, risks: ["contract"], exemplars: [], mustAssert: ["return value"], mustNot: ["network"] },
  ...extra,
});
function withPlan(box, names) {
  box.write(`data/test-plans/${PLAN}.json`, { kind: "test-plan", planId: PLAN, createdAt: "2026-01-01T00:00:00.000Z", repoPath: ".",
    plan: { planId: PLAN, repository: "Example/Repo", headSha: "a".repeat(40), source: { type: "pr", ref: "1" }, status: "ready", blockers: [], targets: names.map((name) => planned(name)), dropped: [], quota: {} } });
}

await check("a session gets the briefs and nothing is written", () => inBox(async (box) => {
  withPlan(box, ["one", "two"]);
  const got = await call(box, "test.author.run", { plan: PLAN, author: "session" });
  assert.deepEqual([got.state, got.data], ["succeeded", { written: 0, failed: [] }], got.errors);
  assert.deepEqual(got.units["1.2"].result.briefs.map((item) => item.brief.title), [title("one"), title("two")]);
  assert.equal(box.git("status", "--porcelain"), "");
  const none = await call(box, "test.author.run", { plan: "plan_00000000000000000000000000", author: "session" });
  assert.equal(none.units["1.1"].error.kind, "plan-not-found");
  const { authoring, ...settings } = JSON.parse(readFileSync(join(augurRoot, "augur.config.json"), "utf8"));
  assert.ok(authoring);
  box.write("home/augur.config.json", settings);
  box.env.AUGUR_HOME = join(box.root, "home");
  const unset = await call(box, "test.author.run", { plan: PLAN, author: "claude-cli" });
  assert.equal(unset.units["1.1"].error.kind, "model-missing");
}));

/** A `claude` that runs `source` with the asked file name in `file`. POSIX only (it is a script). */
function claude(box, source) {
  chmodSync(box.write("bin/claude", `#!/usr/bin/env node
const fs = require("node:fs");
const file = /"file":"([^"]+)"/.exec(fs.readFileSync(0, "utf8"))[1];
const answer = (body) => process.stdout.write(JSON.stringify({ file, body }));
const good = () => answer('describe("x", () => { it("y", () => {}); });');
${source}\n`), 0o755);
}
/** The new tests pass only where src/example.ts says it is fixed. */
function world(box, names) {
  box.write("repo/src/example.ts", "// broken\n");
  box.write("repo/tools/fake-vitest.mjs", `import { readFileSync } from "node:fs";
import { resolve } from "node:path";
const status = readFileSync("src/example.ts", "utf8").includes("fixed") ? "passed" : "failed";
const names = ${JSON.stringify(names)};
process.stdout.write(JSON.stringify({ testResults: names.map((name) => ({ name: resolve("test/" + name + ".test.ts"), status, assertionResults: [{ fullName: "Regression: " + name, title: "Regression: " + name, status, duration: 1, failureMessages: [] }] })) }));
process.exitCode = status === "passed" ? 0 : 1;\n`);
  const before = box.commit("before the fix");
  box.write("repo/src/example.ts", "// fixed\n");
  withPlan(box, names);
  return before;
}
const worktrees = (box) => box.git("worktree", "list").split("\n").length;
const ledger = (box) => box.read("repo/.augur/tests.jsonl").trim().split("\n").map((line) => JSON.parse(line));

if (process.platform === "win32") {
  process.stdout.write("skip - writing tests with the claude stand-in needs a POSIX system\n");
} else {
  await check("each written test is its own unit, and fails before the fix", () => inBox(async (box) => {
    const before = world(box, ["one", "two", "three"]);
    claude(box, 'if (file.includes("two")) answer("not a test"); else good();');
    const made = await call(box, "test.author.run", { plan: PLAN, author: "claude-cli", before }, { waitMs: 50 });
    assert.equal(made.state, "succeeded", made.errors);
    assert.equal(made.lines[0].envelope.chainState, "pending");
    const { runId, beforeRunId, ...data } = made.data;
    assert.deepEqual(data, { written: 2, failed: ["regression:two"] });
    assert.ok(runId.startsWith("r-") && beforeRunId.startsWith("r-"));
    const rows = Object.values(made.units);
    const targets = rows.filter((row) => row.name === "target");
    assert.deepEqual(targets.map((row) => row.error?.kind ?? row.result.key), ["regression:one", "llm-bad-output", "regression:three"]);
    const verify = rows.find((row) => row.name === "verify");
    const ids = ["one", "three"].map((name) => testId(`test/${name}.test.ts`, title(name))).sort();
    assert.deepEqual([[...verify.result.red].sort(), verify.result.green], [ids, []]);
    const named = (name, parent) => rows.find((row) => row.name === name && row.unit.startsWith(`${parent}.`));
    assert.deepEqual(["checkout", "run", "cleanup"].map((name) => named(name, verify.unit).status), ["succeeded", "succeeded", "succeeded"]);
    const last = rows.find((row) => row.name === "run" && row.after === verify.unit);
    assert.deepEqual([last.result.status, last.result.promoted], ["passed", 2]);
    assert.ok(rows.some((row) => row.name === "call" && row.unit.startsWith(`${last.unit}.`)));
    assert.deepEqual(ledger(box).filter((test) => ids.includes(test.id)).map((test) => test.status), ["active", "active"]);
    assert.equal(worktrees(box), 1);
  }));

  await check("without the claude CLI the first target ends the work", () => inBox(async (box) => {
    world(box, ["one", "two"]);
    box.env.PATH = box.bin; // ここまでは node も git も使わない
    const made = await call(box, "test.author.run", { plan: PLAN, author: "claude-cli" });
    assert.deepEqual([made.state, made.units["1.2"].error.kind, made.units["1.2.1"].error.kind, made.units["1.2.2"]], ["failed", "llm-unavailable", "llm-unavailable", undefined], made.errors);
  }));

  await check("no test at all is a failure", () => inBox(async (box) => {
    world(box, ["one"]);
    claude(box, 'answer("network");');
    const made = await call(box, "test.author.run", { plan: PLAN, author: "claude-cli" });
    assert.deepEqual([made.state, made.units["1.2"].error.kind], ["failed", "child-failed"]);
  }));

  await check("cancel while the old version runs still removes the worktree", () => inBox(async (box) => {
    world(box, ["one"]);
    claude(box, "good();");
    box.write("repo/tools/fake-vitest.mjs", `import { writeFileSync } from "node:fs";
writeFileSync(${JSON.stringify(join(box.root, "started"))}, ""); setTimeout(() => {}, 20000);\n`);
    box.git("add", "tools"); box.git("commit", "-qm", "slow runner");
    const running = open(box, "test.author.run", { plan: PLAN, author: "claude-cli", before: box.git("rev-parse", "HEAD") });
    while (!existsSync(join(box.root, "started"))) await wait(20);
    assert.equal(worktrees(box), 2);
    running.child.stdin.write(cancel);
    assert.equal(await running.ended, 0);
    const seen = whole(running.lines);
    assert.equal(seen.state, "cancelled");
    assert.equal(outline(seen.units).targets, "succeeded");
    assert.equal(worktrees(box), 1);
    assert.ok(ledger(box).some((test) => test.name === title("one"))); // 書いた分は残る
  }));
}
