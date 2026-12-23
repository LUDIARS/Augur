// The test registry, runs, reports, flags, evidence and retirement: what Revisor, Concordia and
// Thaleia call.
import { record, testId } from "../lib/sandbox.mjs";
import { closeService, portMask, service } from "../lib/service.mjs";

const PASSING = testId("test/example.test.ts", "suite works");
const COMMAND = testId("test/command.txt", "command passes");
const ledgerFiles = ["repo/.augur/tests.jsonl", "data"];
const verb = (name, argv, extra = {}) => ({ name, argv: ["tests", ...argv], setup: (box) => box.repository(), files: ledgerFiles, ...extra });
const command = (name, argv, extra = {}) => record({ name, file: "test/command.txt", runner: "command", command: argv, anchors: [], domains: { business: [], program: ["shared:tools"] }, ...extra });
const runIdOf = (_box, { previous }) => JSON.parse(previous).runId;

function mixed(box) {
  box.repository({
    records: [
      record(),
      record({ name: "suite fails", domains: { business: ["feature", "billing"], program: ["domain-logic/example"] }, kind: "regression" }),
      record({ name: "suite skips", kind: "guardrail", always: true }),
      record({ name: "suite missing", status: "candidate" }),
      record({ name: "selected", selector: "suite works" }),
      command("command passes", ["node", "-e", "process.stdout.write('ok')"]),
      command("command fails", ["node", "-e", "process.stderr.write('失敗 😀'); process.exit(3)"], { tags: ["bus:local"] }),
      command("command absent", ["no-such-program-xyz"]),
      command("retired", ["node", "-e", ""], { status: "retired", retiredAt: "2026-01-01T00:00:00.000Z", retiredReason: "old" }),
    ],
  });
  box.fakeVitest({
    exit: 1,
    files: [{ name: "test/example.test.ts", status: "failed", assertionResults: [
      { fullName: "suite works", status: "passed", duration: 7.25 },
      { ancestorTitles: ["suite"], title: "fails", status: "failed", duration: 3, failureMessages: ["AssertionError: 期待 1 to be 2", "at x"] },
      { fullName: "suite skips", status: "pending" },
    ] }],
  });
  box.commit("mixed");
}

function brokenLedger(box) {
  box.repository();
  box.write("repo/.augur/tests.jsonl", [
    "not json",
    JSON.stringify({ ...record(), extra: 1 }),
    JSON.stringify({ ...record(), id: "bad id" }),
    JSON.stringify({ ...record({ file: "../out.ts" }), kind: "zzz" }),
    JSON.stringify({ ...record(), runner: "command" }),
    JSON.stringify({ ...record(), createdAt: "yesterday", runs: 1.5 }),
    "",
  ].join("\n"));
}

function inconsistentLedger(box) {
  box.repository({ records: [
    record(),
    { ...record(), id: "t-000000000000" },
    record({ name: "gone", file: "test/gone.test.ts" }),
  ] });
}

function aged(box) {
  const old = "2025-01-01T00:00:00.000Z";
  box.repository({ records: [
    record({ name: "stable", createdAt: old, lastRunAt: old, passStreak: 60, runs: 60 }),
    record({ name: "on probation", createdAt: old, lastRunAt: old, passStreak: 90, runs: 90, status: "probation" }),
    record({ name: "guard", createdAt: old, passStreak: 60, runs: 60, kind: "guardrail" }),
    record({ name: "always", createdAt: old, passStreak: 60, runs: 60, always: true }),
    record({ name: "incident", createdAt: old, passStreak: 60, runs: 60, origin: { type: "incident", ref: "inc-1" } }),
    record({ name: "long gone", createdAt: old, status: "retired", retiredAt: old, retiredReason: "stable" }),
  ] });
}

function flagCase(name, reply) {
  return { name, files: [...ledgerFiles, "requests.json"], teardown: closeService, mask: portMask,
    setup: async (box) => {
      box.repository();
      box.url = await service(box, { "POST /api/local-prs/12/verification": reply });
    },
    steps: [
      { argv: ["tests", "run", "--bundle", "all", "--json"] },
      { argv: (box, { previous }) => ["tests", "verdict", (box.runId = JSON.parse(previous).runId), "--accept", "--by", "neco", "--json"] },
      { argv: (box) => ["tests", "flag", box.runId, "--pr", "12", "--revisor-url", box.url, "--json"] },
    ] };
}

export default [
  verb("list json", ["list", "--json"], { setup: mixed }),
  verb("list text", ["list"], { setup: mixed }),
  verb("list by domain", ["list", "--domain", "feature", "--json"], { setup: mixed }),
  verb("list business side only", ["list", "--domain", "feature", "--business"], { setup: mixed }),
  verb("list program side only", ["list", "--domain", "feature", "--program"], { setup: mixed }),
  verb("list by kind and status", ["list", "--kind", "assurance", "--status", "active"], { setup: mixed }),
  verb("list with an unknown kind", ["list", "--kind", "zzz"]),
  verb("list of another directory", ["list", "--repo", "../empty", "--json"]),
  verb("list of a broken ledger", ["list"], { setup: brokenLedger }),
  verb("lint valid", ["lint", "--json"]),
  verb("lint broken", ["lint", "--json"], { setup: brokenLedger, mask: [[/invalid JSON: [^"\n]*/g, "invalid JSON: <PARSER>"]] }),
  verb("lint inconsistent", ["lint"], { setup: inconsistentLedger }),
  verb("show", ["show", PASSING, "--json"]),
  verb("show missing", ["show", "t-nope"]),
  verb("show without an id", ["show"]),
  verb("run all json", ["run", "--bundle", "all", "--json"]),
  verb("run all text", ["run", "--bundle", "all"]),
  verb("run mixed results", ["run", "--bundle", "all", "--json"], { setup: mixed }),
  verb("run for Revisor by domain", ["run", "--bundle", "domain:feature", "--for-revisor", "--json"], { setup: mixed }),
  verb("run for Revisor failing command", ["run", "--bundle", `ids:${testId("test/command.txt", "command fails")}`, "--for-revisor", "--json"], { setup: mixed }),
  verb("run by ids", ["run", "--bundle", `ids:${COMMAND},${PASSING}`, "--json"]),
  verb("run without promotion", ["run", "--bundle", "all", "--no-promote", "--json"], { setup: mixed }),
  verb("run empty", ["run", "--bundle", "domain:none", "--json"]),
  verb("run empty text", ["run", "--bundle", "domain:none"]),
  verb("run empty for Revisor", ["run", "--bundle", "domain:none", "--for-revisor", "--json"]),
  verb("run a malformed bundle", ["run", "--bundle", "zzz"]),
  verb("run without a bundle", ["run"]),
  verb("run at another head", ["run", "--bundle", "all", "--head", "0".repeat(40)]),
  verb("run on an unknown bus", ["run", "--bundle", "all", "--bus", "nope"]),
  verb("run on a wrapper bus", ["run", "--bundle", "all", "--bus", "wrapped", "--json"], {
    setup: (box) => {
      box.repository({ buses: { wrapped: { type: "wrapper", command: ["node", "tools/wrap.mjs"], env: ["PARITY_VISIBLE"] } }, records: [command("shows env", ["node", "-e", "process.stderr.write(JSON.stringify([process.env.PARITY_VISIBLE, process.env.PARITY_HIDDEN, Object.keys(process.env).filter((k) => k.startsWith('AUGUR_'))])); process.exit(1)"])] });
      box.write("repo/tools/wrap.mjs", 'import { spawnSync } from "node:child_process";\nconst r = spawnSync(process.argv[2], process.argv.slice(3), { stdio: "inherit" });\nprocess.exitCode = r.status;\n');
    },
    env: { PARITY_VISIBLE: "yes", PARITY_HIDDEN: "no" },
  }),
  verb("run times out", ["run", "--bundle", "all", "--json"], { setup: (box) => box.repository({ timeoutMs: 700, records: [command("sleeps", ["node", "-e", "setTimeout(() => {}, 20000)"])] }) }),
  verb("run vitest without a report", ["run", "--bundle", "all", "--json"], {
    setup: (box) => { box.repository(); box.fakeVitest({ exit: 1, raw: "Error: 起動に失敗\n" }); },
    mask: [[/invalid vitest JSON reporter output: [^"\n]*/g, "invalid vitest JSON reporter output: <PARSER>"]],
  }),
  verb("run vitest exits non-zero after passing", ["run", "--bundle", "all", "--json"], { setup: (box) => { box.repository(); box.fakeVitest({ exit: 1, files: [{ name: "test/example.test.ts", assertionResults: [{ fullName: "suite works", status: "passed", duration: 1 }] }] }); } }),
  verb("run long output is cut in UTF-16 units", ["run", "--bundle", "all", "--json"], { setup: (box) => box.repository({ records: [command("prints", ["node", "-e", "process.stdout.write('😀あ'.repeat(3000)); process.exit(1)"])] }) }),
  verb("run in a directory without configuration", ["run", "--repo", "../empty", "--bundle", "all"]),
  { name: "run, then report, verdict and runs", setup: mixed, files: ledgerFiles, steps: [
    { argv: ["tests", "run", "--bundle", "all", "--json"] },
    { argv: (box, context) => ["tests", "report", runIdOf(box, context), "--json"] },
    { argv: (box, context) => ["tests", "verdict", JSON.parse(context.previous).run?.runId ?? JSON.parse(context.previous).runId, "--reject", "--by", "neco", "--note", "直す", "--json"] },
    { argv: ["tests", "runs", "--json"] },
    { argv: ["tests", "runs"] },
    { argv: ["tests", "show", PASSING, "--json"] },
  ] },
  { name: "report markdown and text", setup: mixed, steps: [
    { argv: ["tests", "run", "--bundle", "all", "--json"] },
    { argv: (box, context) => ["tests", "report", (box.runId = runIdOf(box, context)), "--markdown"] },
    { argv: (box) => ["tests", "report", box.runId] },
  ] },
  { name: "run cached", setup: (box) => box.repository(), files: ledgerFiles, steps: [
    { argv: ["tests", "run", "--bundle", "all", "--json"] },
    { argv: ["tests", "run", "--bundle", "all", "--cached", "--json"] },
  ] },
  verb("report of an unknown run", ["report", "r-nope"]),
  verb("verdict without a decision", ["verdict", "r-nope"]),
  verb("runs filtered", ["runs", "--status", "failed", "--json"]),
  verb("sweep preview", ["sweep", "--now", "2026-03-01T00:00:00.000Z", "--json"], { setup: aged }),
  verb("sweep applied", ["sweep", "--now", "2026-03-01T00:00:00.000Z", "--apply"], { setup: aged }),
  verb("revive", ["revive", testId("test/example.test.ts", "long gone"), "--json"], { setup: aged }),
  verb("revive an active test", ["revive", PASSING]),
  verb("prune preview", ["prune", "--json"], { setup: aged }),
  verb("prune applied", ["prune", "--apply"], { setup: aged, files: ["repo/.augur/tests.jsonl", "repo/test"] }),
  flagCase("flag accepted by Revisor", [200, { ok: true }]),
  flagCase("flag unsupported by Revisor", [404, { error: "not found" }]),
  flagCase("flag rejected by Revisor", [409, { error: "head moved" }]),
  flagCase("flag when Revisor breaks", [500, { error: "boom" }]),
  verb("flag without a pull request", ["flag", "r-nope"]),
  verb("evidence of an unknown run", ["evidence", "r-nope"]),
];
