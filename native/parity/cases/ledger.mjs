// The test registry, runs, reports, flags, evidence and retirement: what Revisor, Concordia and
// Thaleia call.
import { chmodSync, readFileSync, rmSync } from "node:fs";
import { join } from "node:path";
import { augurRoot, record, testId } from "../lib/sandbox.mjs";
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

/** Runs `argv` as a command test and reports what the child saw (it always fails, so the output is kept). */
const commands = (list, config = {}) => (box) => {
  box.repository({ ...config, records: list.map(([name, argv, extra]) => command(name, argv, extra)) });
  box.write("repo/tools/show.mjs", "process.stderr.write(JSON.stringify(process.argv.slice(2)));\nprocess.exitCode = 1;\n");
};
const SHOW = ["node", "tools/show.mjs"];

/** The usual vitest entry and more, with the stand-in's raw stdout and exit code. */
const vitest = (records, spec) => (box) => {
  box.repository({ records });
  box.fakeVitest(spec);
};
const assertions = (list, extra = {}) => ({ files: [{ name: "test/example.test.ts", assertionResults: list, ...extra }] });
const FILE_LEVEL = record({ name: "test/example.test.ts" });

function changed(box) {
  box.repository({ impact: { callerDepth: 1 }, records: [
    record({ name: "changed directly", anchors: ["z-other", "anchor-b"] }),
    record({ name: "reached by a caller", anchors: ["anchor-c", "anchor-a"] }),
    record({ name: "always", anchors: [], always: true }),
    record({ name: "untouched", anchors: ["elsewhere"] }),
    record({ name: "touched but retired", anchors: ["anchor-b"], status: "retired" }),
  ] });
  const review = JSON.parse(readFileSync(join(augurRoot, "test", "tests", "fixtures", "anatomia", "pr-review.json"), "utf8"));
  review.diff.anchors = { ...review.diff.anchors, added: [], changed: ["anchor-b"], all: ["anchor-b"] };
  box.anatomia({
    "pr-review": review,
    callers: { hits: ["anchor-a", "anchor-b", "anchor-c"].map((anchor) => ({ name: anchor, signature: "", filePath: "src/a.ts", startLine: 1, endLine: 2, anchor, fanIn: 0, fanOut: 0 })) },
  });
}

const git = (change) => (box) => {
  box.repository();
  change(box);
};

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
      box.repository({ buses: { wrapped: { type: "wrapper", command: ["node", "tools/wrap.mjs", "{cwd}|{cwd_posix}", "{cmd}"], env: ["PARITY_VISIBLE", "AUGUR_HOME"] } }, records: [command("shows env", ["node", "-e", "process.stderr.write(JSON.stringify([process.argv.slice(1), process.env.PARITY_VISIBLE, process.env.PARITY_HIDDEN, Object.keys(process.env).filter((k) => k.startsWith('AUGUR_'))])); process.exit(1)", "it's a 'quoted' 引数"])] });
      box.write("repo/tools/wrap.mjs", 'import { spawnSync } from "node:child_process";\nprocess.stderr.write(`${process.argv[2]}\\n`);\nprocess.exitCode = spawnSync("sh", ["-c", process.argv[3]], { stdio: "inherit" }).status;\n');
    },
    env: { PARITY_VISIBLE: "yes", PARITY_HIDDEN: "no" },
  }),
  verb("run on a wrapper bus reads dollar signs as replacement patterns", ["run", "--bundle", "all", "--json"], {
    setup: commands([["dollars", ["a$$b", "a$&b", "a$`b", "^end$", "$1 $"]]], { defaultBus: "echo", buses: { echo: { type: "wrapper", command: [...SHOW, "<{cmd}>", "{cmd}{cmd}", "no placeholder"] } } }),
  }),
  verb("run without a shell", ["run", "--bundle", "all", "--json"], {
    setup: (box) => {
      commands([
        ["arguments", [...SHOW, "a b", "$HOME", "*", "", "引数 😀"]],
        ["no shebang", ["./tools/plain.sh", "x y"]],
        ["not executable", ["./tools/show.mjs"]],
        ["a directory", ["./tools"]],
        ["missing by path", ["./tools/none"]],
        ["killed", ["sh", "-c", "echo before; kill -9 $$"]],
        ["silent failure", ["sh", "-c", "exit 7"]],
        ["fails on stdout", ["sh", "-c", "echo said; exit 1"]],
      ])(box);
      chmodSync(box.write("repo/tools/plain.sh", 'echo "ran with $1" >&2\nexit 4\n'), 0o755);
    },
  }),
  verb("run an empty command", ["run", "--bundle", "all"], { setup: commands([["empty", [""]]]) }),
  verb("run the other runners", ["run", "--bundle", "all", "--json"], {
    setup: commands(["cargo", "gtest", "unity"].flatMap((runner) => [
      [`${runner} by name`, undefined, { runner }],
      [`${runner} by selector`, undefined, { runner, selector: "Suite.Case" }],
    ]), { runners: { cargo: { command: [...SHOW, "test"] }, gtest: { command: SHOW }, unity: { command: SHOW } } }),
  }),
  verb("run times out", ["run", "--bundle", "all", "--json"], { setup: (box) => box.repository({ timeoutMs: 700, records: [command("sleeps", ["node", "-e", "setTimeout(() => {}, 20000)"])] }) }),
  verb("run vitest without a report", ["run", "--bundle", "all", "--json"], {
    setup: (box) => { box.repository(); box.fakeVitest({ exit: 1, raw: "Error: 起動に失敗\n" }); },
    mask: [[/invalid vitest JSON reporter output: [^"\n]*/g, "invalid vitest JSON reporter output: <PARSER>"]],
  }),
  verb("run vitest exits non-zero after passing", ["run", "--bundle", "all", "--json"], { setup: (box) => { box.repository(); box.fakeVitest({ exit: 1, files: [{ name: "test/example.test.ts", assertionResults: [{ fullName: "suite works", status: "passed", duration: 1 }] }] }); } }),
  verb("run long output is cut in UTF-16 units", ["run", "--bundle", "all", "--json"], { setup: (box) => box.repository({ records: [command("prints", ["node", "-e", "process.stdout.write('😀あ'.repeat(3000)); process.exit(1)"])] }) }),
  verb("run in a directory without configuration", ["run", "--repo", "../empty", "--bundle", "all"]),
  verb("run times out with a grandchild", ["run", "--bundle", "all", "--json"], { setup: commands([["leaves a child", ["sh", "-c", "echo out; sleep 20 & echo err >&2"]]], { timeoutMs: 700 }) }),
  verb("run vitest times out", ["run", "--bundle", "all", "--json"], { setup: (box) => { box.repository({ timeoutMs: 700, records: [record()] }); box.write("repo/tools/fake-vitest.mjs", "setTimeout(() => {}, 20000);\n"); } }),
  verb("run vitest that is killed", ["run", "--bundle", "all", "--json"], { setup: (box) => { box.repository({ records: [record()] }); box.write("repo/tools/fake-vitest.mjs", 'process.kill(process.pid, "SIGKILL");\n'); } }),
  verb("run vitest that is absent", ["run", "--bundle", "all", "--json"], { setup: (box) => box.repository({ records: [record()], runners: { vitest: { command: ["no-such-vitest"] } } }) }),
  verb("run vitest arguments", ["run", "--bundle", "all", "--json"], { setup: (box) => {
    box.repository({ runners: { vitest: { command: [...SHOW], selectorFlag: "--testNamePattern" } }, records: [record(), record({ name: "b", file: "test/command.txt" }), record({ name: "c" }), record({ name: "d", selector: "suite d" })] });
    box.write("repo/tools/show.mjs", "process.stderr.write(JSON.stringify(process.argv.slice(2)));\n");
  } }),
  verb("run vitest with a reporter of its own", ["run", "--bundle", "all", "--json"], { setup: (box) => {
    box.repository({ runners: { vitest: { command: [...SHOW, "--reporter", "json"] } }, records: [record()] });
    box.write("repo/tools/show.mjs", "process.stdout.write(JSON.stringify(process.argv.slice(2)));\n");
  } }),
  verb("run vitest report among other output", ["run", "--bundle", "all", "--json"], { setup: vitest([record()], { raw: 'boot {mode: test}\n{"level":"info","msg":"} {"}\n{"testResults":[{"name":"/elsewhere/test/example.test.ts","assertionResults":[{"fullName":"suite works","status":"passed","duration":2.5}]}]}\nteardown {done}\n' }) }),
  verb("run vitest output without testResults", ["run", "--bundle", "all", "--json"], { setup: vitest([record()], { raw: '{"level":"info"}' }) }),
  verb("run vitest without the file", ["run", "--bundle", "all", "--json"], { setup: vitest([record()], { files: Array.from({ length: 12 }, (_, index) => ({ name: `test/other-${index}.test.ts`, assertionResults: [] })) }) }),
  verb("run vitest without the test", ["run", "--bundle", "all", "--json"], { setup: vitest([record(), record({ name: "" + "長い名前".repeat(300) })], assertions([...Array.from({ length: 11 }, (_, index) => ({ ancestorTitles: ["other", ""], title: `test ${index}`, status: "passed" })), { status: "passed" }])) }),
  verb("run vitest by a name prefix", ["run", "--bundle", "all", "--json"], { setup: vitest([record({ name: "suite" })], assertions([{ fullName: "suite works", status: "todo" }])) }),
  verb("run vitest failure without messages", ["run", "--bundle", "all", "--json"], { setup: vitest([record(), record({ name: "odd" }), record({ name: "from file" })], { exit: 1, ...assertions([{ fullName: "suite works", status: "failed", failureMessages: [] }, { fullName: "odd", status: "exploded", failureMessages: [1, "real"] }, { fullName: "from file", status: "failed" }], { message: "the file broke" }) }) }),
  verb("run a whole file", ["run", "--bundle", "all", "--json"], { setup: vitest([FILE_LEVEL], assertions([{ fullName: "a", status: "passed", duration: 0.1 }, { fullName: "b", status: "skipped", duration: 0.2 }])) }),
  verb("run a whole file with failures", ["run", "--bundle", "all", "--json"], { setup: vitest([FILE_LEVEL], { exit: 1, ...assertions([{ fullName: "a", status: "failed", failureMessages: ["one"] }, { fullName: "b", status: "broken", failureMessages: ["two"] }, { fullName: "c", status: "passed" }]) }) }),
  verb("run a whole file with broken assertions only", ["run", "--bundle", "all", "--json"], { setup: vitest([FILE_LEVEL], { exit: 1, ...assertions([{ fullName: "b", status: "broken" }, { fullName: "c" }]) }) }),
  verb("run a whole skipped file", ["run", "--bundle", "all", "--json"], { setup: vitest([FILE_LEVEL], assertions([{ fullName: "a", status: "skipped" }])) }),
  verb("run a whole file that was not collected", ["run", "--bundle", "all", "--json"], { setup: vitest([FILE_LEVEL], { exit: 1, ...assertions([], { message: "Failed to load module" }) }) }),
  verb("run a whole empty file", ["run", "--bundle", "all", "--json"], { setup: vitest([FILE_LEVEL], assertions([])) }),
  verb("run a test with a negative duration", ["run", "--bundle", "all"], { setup: vitest([record()], assertions([{ fullName: "suite works", status: "passed", duration: -1 }])) }),
  verb("run by change", ["run", "--bundle", "pr", "--json"], { setup: changed, files: [...ledgerFiles, "Anatomia/calls.jsonl"] }),
  verb("run by change against a base", ["run", "--bundle", "pr:origin/main", "--for-revisor"], { setup: changed, files: [...ledgerFiles, "Anatomia/calls.jsonl"] }),
  verb("run by change without Anatomia", ["run", "--bundle", "pr", "--for-revisor"]),
  verb("run promotes a candidate", ["run", "--bundle", `ids:${PASSING}, ${COMMAND},,t-unknown`], { setup: (box) => box.repository({ records: [record({ status: "candidate" }), command("command passes", ["true"], { status: "retired", retiredAt: "2026-01-01T00:00:00.000Z" })] }) }),
  verb("run promotes no candidate when asked", ["run", "--bundle", `ids:${PASSING}`, "--no-promote"], { setup: (box) => box.repository({ records: [record({ status: "candidate" })] }) }),
  verb("run retires on the way", ["run", "--bundle", "domain:shared:tools"], { setup: (box) => {
    const old = { createdAt: "2025-01-01T00:00:00.000Z", passStreak: 29 };
    box.repository({ retirement: { probationAfterDays: 1 }, records: [
      command("reaches probation", ["true"], old),
      command("one pass short", ["true"], { ...old, passStreak: 28 }),
      command("fails on probation", ["false"], { ...old, status: "probation" }),
      command("is retired", ["true"], { ...old, status: "probation" }),
      record({ name: "not in the bundle", ...old, passStreak: 30 }),
    ] });
  } }),
  verb("run an unhealthy ledger", ["run", "--bundle", "all"], { setup: inconsistentLedger }),
  verb("run in a busy ledger", ["run", "--bundle", "all"], { setup: (box) => { box.repository(); box.write("repo/.augur/tests.jsonl.lock", ""); } }),
  verb("run with an unknown option", ["run", "--bundle", "all", "--bas", "x"]),
  { name: "run at the same head in upper case", setup: (box) => { box.head = box.repository(); }, files: ledgerFiles, steps: [{ argv: (box) => ["tests", "run", "--bundle", "all", "--head", box.head.toUpperCase(), "--json"] }] },
  verb("run at a detached head", ["run", "--bundle", "all", "--json"], { setup: git((box) => box.git("checkout", "-q", "--detach")) }),
  verb("run with packed refs", ["run", "--bundle", "all", "--json"], { setup: git((box) => { box.git("checkout", "-q", "-b", "feature/x"); box.git("pack-refs", "--all"); }) }),
  verb("run in a worktree", ["run", "--repo", "../work", "--bundle", "all", "--json"], { setup: git((box) => box.git("worktree", "add", "-q", "-b", "side", "../work")), files: ["work/.augur/tests.jsonl", "data"] }),
  verb("run before the first commit", ["run", "--bundle", "all", "--json"], { setup: git((box) => box.git("checkout", "-q", "--orphan", "fresh")) }),
  verb("run outside git", ["run", "--bundle", "all", "--json"], { setup: git((box) => rmSync(join(box.repo, ".git"), { recursive: true })) }),
  verb("run with a broken git file", ["run", "--bundle", "all"], { setup: git((box) => { rmSync(join(box.repo, ".git"), { recursive: true }); box.write("repo/.git", "nonsense\n"); }) }),
  { name: "run cached for another bundle", setup: (box) => box.repository(), files: ledgerFiles, steps: [
    { argv: ["tests", "run", "--bundle", "all", "--json"] },
    { argv: ["tests", "run", "--bundle", "domain:feature", "--cached", "--json"] },
  ] },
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
