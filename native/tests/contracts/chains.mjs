// augur chain の contract.log.inject と contract.report.read を、本物の augur と小さなリポで確かめる
// (spec/interface/contract-operations.md の受け入れケース)。CTest の contracts.chains が起動する。
//   node native/tests/contracts/chains.mjs <augur の実行ファイル>
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { cpSync, readFileSync, rmSync, writeFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { Sandbox } from "../../parity/lib/sandbox.mjs";
import { cancel, check, outline, request, start, whole } from "../app/chain_client.mjs";

const augur = resolve(process.argv[2]);
const fixture = join(dirname(fileURLToPath(import.meta.url)), "wrapped");

async function inBox(body) {
  const box = new Sandbox();
  box.project = (name) => {
    const path = join(box.root, name);
    cpSync(fixture, path, { recursive: true });
    return path;
  };
  try {
    await body(box);
  } finally {
    rmSync(box.root, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
  }
}
const open = (box, operation, fields, ctx) => {
  const running = start(augur, ["chain", operation], { cwd: box.root, env: box.env });
  running.child.stdin.write(request(fields, ctx));
  return running;
};
async function call(box, operation, fields, ctx) {
  const running = open(box, operation, fields, ctx);
  const code = await running.ended;
  return { code, lines: running.lines, errors: running.errors(), ...(running.lines[0]?.envelope ? whole(running.lines) : {}) };
}
const source = (project) => readFileSync(join(project, "src/geo/shape.cpp"), "utf8");
const inject = (box, mode, fields) => call(box, "contract.log.inject", { mode, ...fields });

await check("inject reports each project and writes once", () => inBox(async (box) => {
  const projects = [box.project("one"), box.project("two")];
  const before = source(projects[0]);
  const looked = await inject(box, "check", { projects });
  assert.deepEqual([looked.state, looked.data], ["succeeded", { applied: 0, pending: 2, orphaned: 0, unresolved: 0, staleModule: 0, filesChanged: 0 }], looked.errors);
  const dry = await inject(box, "apply", { projects, dryRun: true });
  assert.deepEqual([dry.data.filesChanged, dry.units["1.1"].effect, source(projects[0])], [2, "none", before]);

  const applied = await inject(box, "apply", { projects });
  assert.deepEqual([applied.state, applied.data.applied, applied.data.filesChanged], ["succeeded", 2, 2], applied.errors);
  assert.deepEqual(outline(applied.units), { "contract-inject": "succeeded", projects: "succeeded", "project/0": "succeeded", "project/1": "succeeded" });
  assert.deepEqual([applied.units["1.1.1"].result.project, applied.units["1.1.1"].result.files, applied.units["1.1.1"].effect], [projects[0], ["src/geo/shape.cpp"], "committed"]);
  const written = source(projects[0]);
  assert.notEqual(written, before);
  const again = await inject(box, "apply", { projects });
  assert.deepEqual([again.data.filesChanged, source(projects[0])], [0, written]);
  const removed = await inject(box, "remove", { projects });
  assert.deepEqual([removed.data.filesChanged, source(projects[0])], [2, before]);
}));

await check("a broken project fails alone", () => inBox(async (box) => {
  const projects = ["one", "two", "three"].map((name) => box.project(name));
  writeFileSync(join(projects[1], "augur.inject.json"), "{");
  const applied = await inject(box, "apply", { projects });
  assert.deepEqual(["project/0", "project/1", "project/2", "projects"].map((name) => outline(applied.units)[name]), ["succeeded", "config-invalid", "succeeded", "child-failed"]);
  assert.deepEqual([applied.state, applied.units["1.1"].effect], ["failed", "partial"]);

  writeFileSync(join(projects[1], "augur.inject.json"), JSON.stringify({ service: "x", include: ["src/**/*.ts"] }));
  writeFileSync(join(projects[1], "src/x.ts"), "export {};\n");
  const script = await inject(box, "check", { projects: [projects[1]] });
  assert.equal(script.units["1.1.1"].error.kind, "script-contracts");
  const code = async (fields) => (await inject(box, "check", fields)).lines[0].code;
  assert.equal(await code({ projects: [] }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code({ projects, rules: ["nothing"] }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code({ projects, diffBase: "main", analysis: "x.json" }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code({ projects: Array(5).fill(projects[0]), diffBase: "main" }), "AUGUR_INVALID_ARGUMENT");
}));

const review = (name) => ({
  temporary: true,
  diff: { available: true, head: null, files: [{ path: "src/geo/shape.cpp", status: "modified", added: [{ anchor: "a1", name, line: 4 }], changed: [], removed: [] }], anchors: { added: ["a1"], changed: [], all: ["a1"] } },
  domain: { targetDomains: [], dualLayer: { unclassifiedAnchors: [] } }, quality: { changedFunctions: [] }, architecture: { changedViolations: [] },
});
await check("diffBase asks Anatomia first and keeps only what was added", () => inBox(async (box) => {
  const projects = [box.project("one")];
  const away = await inject(box, "apply", { projects, diffBase: "main" });
  assert.deepEqual([away.units["1.1.1"].error.kind, away.units["1.1"].error.kind, away.units["1.2"]], ["anatomia-unavailable", "child-failed", undefined]);
  box.anatomia({ "pr-review": review("other") });
  const none = await inject(box, "apply", { projects, diffBase: "main" });
  assert.deepEqual([none.state, none.data.filesChanged, none.units["1.1.1"].result], ["succeeded", 0, { changed: 1 }], none.errors);
  box.anatomia({ "pr-review": review("geo::area") });
  const some = await inject(box, "apply", { projects, diffBase: "main" });
  assert.equal(some.data.filesChanged, 1);
  assert.equal(some.units["1.2"].after, "1.1");
  assert.equal(box.read("Anatomia/calls.jsonl").trim().split("\n").length, 2);
}));

// ---- 報告
/** An injected project, and a writer of its log lines. */
function recorded(box) {
  const project = box.project("one");
  const ran = spawnSync(augur, ["inject", "apply", "--project", project], { env: box.env, encoding: "utf8" });
  assert.equal(ran.status, 0, ran.stderr);
  const [, id] = /ContractSpec\{"C-AREA", "([0-9a-f]{8})"/.exec(source(project));
  const line = (msg, time, ctx = {}) => `${JSON.stringify({ time, msg, ctx: { contract: "C-AREA", id, ...ctx } })}\n`;
  return { project, line };
}
const day = (hour) => `2026-01-02T0${hour}:00:00.000Z`;
const report = (box, fields) => call(box, "contract.report.read", { since: null, ...fields });
const cli = (box, ...argv) => JSON.parse(spawnSync(augur, ["contracts", "report", ...argv], { cwd: box.root, env: box.env, encoding: "utf8" }).stdout);

await check("the report counts each log and equals the command's", () => inBox(async (box) => {
  const { project, line } = recorded(box);
  for (let at = 0; at < 6; ++at)
    box.write(`one/logs/app-${at}.jsonl`, line("contract observed", day(at + 1)) + "not json\n"
      + (at % 2 === 0 ? line("contract violated", day(2), { phase: "post", reason: `理由 ${at}` }) : ""));
  const got = await report(box, { project });
  assert.equal(got.state, "succeeded", got.errors);
  assert.deepEqual(got.data, { covered: 0, violated: 1, uncovered: 0, undated: 0, acceptance: null });
  assert.deepEqual(got.units["1.1"].result, { contracts: 1, injected: 1 });
  assert.deepEqual(got.units["1.2"].result, { files: 6, skipped: 0 });
  assert.deepEqual(Object.values(got.units).filter((row) => row.name === "log").map((row) => row.result).sort((a, b) => (a.file < b.file ? -1 : 1))[0], { file: "app-0.jsonl", lines: 3, events: 2, undated: 0 });
  const [entry] = got.units["1.3"].result.contracts;
  assert.deepEqual(entry, { id: "C-AREA", state: "violated", calls: 9, violations: 3, reasons: ["post: 理由 4", "post: 理由 2", "post: 理由 0"] });
  // 並べて読んでも、順に読む今のコマンドと同じ数と、同じ並びの理由
  const [same] = cli(box, "--project", project, "--all", "--json").contracts;
  assert.deepEqual([same.calls, same.violationTotal, same.latestReasons.map((reason) => reason.reason)], [9, 3, ["理由 4", "理由 2", "理由 0"]]);

  const accepted = await report(box, { project, since: day(3), acceptance: true });
  assert.deepEqual(accepted.data.acceptance, cli(box, "--project", project, "--since", day(3), "--acceptance"));
  assert.deepEqual([accepted.data.covered, accepted.data.acceptance[0].met], [1, true]);
}));

await check("missing evidence is a failure, not an uncovered contract", () => inBox(async (box) => {
  const { project, line } = recorded(box);
  const absent = await report(box, { project });
  assert.deepEqual([absent.state, absent.units["1.2"].error.kind, absent.units["1.3"].status], ["failed", "logs-missing", "skipped"]);
  const nowhere = await report(box, { project: box.repo });
  assert.equal(nowhere.units["1.1"].error.kind, "manifest-missing");

  for (let at = 0; at < 201; ++at) box.write(`many/${at}.jsonl`, line("contract observed", day(1)));
  const many = await report(box, { project, logs: "many" });
  assert.equal(many.units["1.2"].error.kind, "unit-limit");

  const manifest = JSON.parse(box.read("one/augur.contracts.json"));
  manifest.contracts[0].sample = 0.5;
  box.write("one/augur.contracts.json", manifest);
  const sampled = await report(box, { project, since: day(1), acceptance: true });
  assert.equal(sampled.units["1.1"].error.kind, "sampling-refused");
  manifest.contracts[0].module = "contracts/shape.contract.ts";
  box.write("one/augur.contracts.json", manifest);
  assert.equal((await report(box, { project })).units["1.1"].error.kind, "script-contracts");
  const code = async (fields) => (await report(box, { project, ...fields })).lines[0].code;
  assert.equal(await code({ acceptance: true }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code({ since: "yesterday" }), "AUGUR_INVALID_ARGUMENT");
  assert.equal(await code({ since: undefined }), "AUGUR_INVALID_ARGUMENT");
}));

await check("a large report is pending first, and cancel stops the reading", () => inBox(async (box) => {
  const { project, line } = recorded(box);
  const block = line("contract observed", day(1)).repeat(20_000);
  for (let at = 0; at < 8; ++at) box.write(`one/logs/app-${at}.jsonl`, block.repeat(4));
  const running = open(box, "contract.report.read", { project, since: null }, { waitMs: 10 });
  await running.until((lines) => lines.length > 1);
  assert.equal(running.lines[0].envelope.chainState, "pending");
  running.child.stdin.write(cancel);
  assert.equal(await running.ended, 0);
  const seen = whole(running.lines);
  assert.equal(seen.state, "cancelled");
  assert.equal(outline(seen.units).summary, "skipped");
}));
