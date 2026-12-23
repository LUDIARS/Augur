// The test registry, runs, reports, flags, evidence and retirement: what Revisor, Concordia and
// Thaleia call.
import { chmodSync, readFileSync, rmSync } from "node:fs";
import { createServer } from "node:http";
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";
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

/** Two files that only retired tests use, and one that an active test shares. */
function retiredFiles(box) {
  const retired = { status: "retired", retiredAt: "2026-01-01T00:00:00.000Z", retiredReason: "inactive" };
  box.repository({ records: [
    record(),
    record({ name: "shared", ...retired }),
    record({ name: "b", file: "test/old b.test.ts", ...retired }),
    record({ name: "a", file: "test/old a.test.ts", ...retired }),
    record({ name: "a too", file: "test/old a.test.ts", ...retired }),
  ] });
  for (const name of ["a", "b"]) box.write(`repo/test/old ${name}.test.ts`, "export {};\n");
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

/** Runs the usual bundle, accepts it, then flags it with `argv` (a function of the box). */
function flagSteps(name, replies, argv, { judge = ["--accept", "--by", "neco"], setup = (box) => box.repository(), env } = {}) {
  return { name, files: [...ledgerFiles, "requests.json"], teardown: closeService, mask: portMask, env,
    setup: async (box) => {
      setup(box);
      box.url = await service(box, replies);
    },
    steps: [
      { argv: ["tests", "run", "--bundle", "all", "--json"] },
      ...(judge === null ? [] : [{ argv: (box, { previous }) => ["tests", "verdict", (box.runId = JSON.parse(previous).runId), ...judge, "--json"] }]),
      { argv: (box, { previous }) => ["tests", "flag", (box.runId ??= JSON.parse(previous).runId), ...argv(box)] },
    ] };
}
const LIST = "GET /api/local-prs?view=summary&state=open";
const VERIFY = (id) => `POST /api/local-prs/${id}/verification`;
const byNumber = (name, list, number = "#12") => flagSteps(name, { [LIST]: list, [VERIFY("id-12")]: [200, {}] }, (box) => ["--pr", number, "--revisor-url", box.url]);

/** Like service(), for answers that are not JSON. */
async function rawService(box, status, headers, body) {
  box.server = createServer((_request, response) => { response.writeHead(status, headers); response.end(body); });
  await new Promise((done) => box.server.listen(0, "127.0.0.1", done));
  box.url = `http://127.0.0.1:${box.server.address().port}`;
}
const flagRaw = (name, ...reply) => ({ ...flagSteps(name, {}, (box) => ["--pr", "12", "--revisor-url", box.url]), setup: async (box) => { box.repository(); await rawService(box, ...reply); } });

const SCENARIO = "GET /api/projects/pf%2Fproject/ux-design/scenarios/scenario%201/workspace";
const EVIDENCE = "POST /api/projects/pf%2Fproject/ux-design/scenarios/scenario%201/evidence";
const WORKSPACE = [200, { workspace: { scenario: { revision: 7 }, useCases: [{ id: "other", revision: 1 }, { id: "use-1", revision: 3 }] } }];
/** Two tests with UX references, run once; then `argv` publishes. `mapping` replaces praeforma.json. */
function evidenceSteps(name, replies, argvs, mapping) {
  return { name, files: [...ledgerFiles, "requests.json"], teardown: closeService, mask: portMask,
    setup: async (box) => {
      box.repository({ records: [
        record({ uxRefs: ["UX-Z", "UX-1", "UX-A"] }),
        command("command fails", ["sh", "-c", "echo 失敗 >&2; exit 1"], { uxRefs: ["UX-1", "UX-S"] }),
        command("no references", ["true"]),
      ] });
      box.url = await service(box, replies);
      box.write("repo/.augur/praeforma.json", mapping ?? { baseUrl: `${box.url}/`, projectId: "pf/project", sourceProjectKey: "Cc", scenarios: { "UX-1": { scenarioId: "scenario 1", useCaseId: "use-1" }, "UX-S": { scenarioId: "scenario 1", useCaseId: null } } });
    },
    steps: [
      { argv: ["tests", "run", "--bundle", "all", "--json"] },
      ...argvs.map((argv) => ({ argv: (box, { previous }) => ["tests", argv[0], (box.runId ??= JSON.parse(previous).runId), ...argv.slice(1)] })),
    ] };
}
const badMapping = (name, mapping) => evidenceSteps(`evidence with ${name}`, {}, [["evidence"]], mapping);

/** The usual repository with one contract on a TypeScript function that is not called. */
function scriptContracts(box) {
  box.repository();
  box.write("repo/augur.inject.json", { service: "geo", include: ["src/**/*.ts"] });
  box.write("repo/src/area.ts", "export function area(size: number): number {\n  return size * size;\n}\n");
  box.write("repo/contracts/area.contract.ts", "export default { pre: (size: number) => size >= 0 };\n");
  box.write("repo/augur.contracts.json", { version: 1, contracts: [{ id: "C-1", criterion: "C-1 area: 負の大きさは無い", symbol: "area", file: "src/area.ts", module: "contracts/area.contract.ts" }] });
}

// ---- Contracts on C++ functions, observed while the stored run r-1 was running.
const cppContract = (id, symbol, extra = {}) => ({ id, criterion: `${symbol} を守る`, symbol, file: "src/shape.cpp", module: "contracts/shape.hpp", ...extra });
const cppManifest = (contracts, extra = {}) => ({ version: 1, contractsDir: "contracts", importFrom: "augur/contract_runtime.hpp", runtimeFile: "include/augur/contract_runtime.hpp", contracts, ...extra });
const WRAPPED = [cppContract("C-1", "area"), cppContract("契約-長い名前", "Box.volume"), cppContract("C-3", "Box.label")];

function cppContracts(box, options) {
  box.repository(options);
  box.write("repo/src/shape.cpp", [
    "int area(int width, int height) { return width * height; }",
    "class Box {",
    " public:",
    "  int volume() const { return side_ * side_; }",
    "  int label(int x) { return x; }",
    " private:",
    "  int side_ = 1;",
    "};",
    "",
  ].join("\n"));
  box.write("repo/contracts/shape.hpp", "#pragma once\ninline const auto shape_checks = augur::predicates([](int) { return true; });\n");
  box.write("repo/augur.inject.json", { service: "geo", include: ["src/**/*.cpp"], rules: { "contract-wrap": true } });
  box.write("repo/augur.contracts.json", cppManifest(WRAPPED));
}

const observation = (msg, contract, id, ctx, time = "2026-01-05T00:00:00.500Z") => ({ time, msg, ctx: { contract, id, ...ctx } });
/** Two events on each side of the window's ends, violations in every phase, and lines that belong to nobody. */
const duringTheRun = (ids) => [
  observation("contract observed", "C-1", ids["C-1"], {}, "2026-01-04T23:59:59.999Z"),
  observation("contract observed", "C-1", ids["C-1"], {}, "2026-01-05T00:00:00.000Z"),
  observation("contract observed", "C-1", ids["C-1"], {}, "2026-01-05T09:00:01.000+09:00"),
  observation("contract observed", "C-1", ids["C-1"], {}, "2026-01-05T00:00:01.001Z"),
  observation("contract observed", "C-1", ids["C-1"], {}, null),
  observation("contract violated", "C-1", "00000000"),
  observation("contract violated", "C-9", ids["C-1"]),
  ...["pre", "post", "postThrow", "invariant", "zzz"].map((phase, index) => observation("contract violated", "契約-長い名前", ids["契約-長い名前"], { phase, reason: `${phase} が破れた | 😀\n${index} 行目`, where: "src/shape.cpp:4" }, `2026-01-05T00:00:00.${100 + index}Z`)),
  observation("contract predicate threw", "契約-長い名前", ids["契約-長い名前"], { reason: "half \ud83d pair" }, "2026-01-05T00:00:00.900Z"),
];
const WINDOW = { flag: undefined, verdict: { decision: "accept", by: "neco", at: "2026-01-05T00:00:02.000Z" } };

/** The markers `inject apply` has just written, by contract id. */
const markers = (box) => Object.fromEntries([...box.read("repo/src/shape.cpp").matchAll(/ContractSpec\{"([^"]+)", "([0-9a-f]{8})"/g)].map((hit) => [hit[1], hit[2]]));

/**
 * Wraps the functions, writes the log, lets `edit` spoil something, then runs each of `argvs` for r-1.
 * The commands run outside the repository: the Node edition logs its own contracts to <cwd>/logs.
 */
function contractSteps(name, argvs, { edit = () => {}, events = duringTheRun, run = {}, env } = {}) {
  let ready;
  const prepare = (box) => {
    if (ready === box) return;
    ready = box;
    box.write("repo/logs/contracts.jsonl", events(markers(box)).map((line) => `${JSON.stringify(line)}\n`).join(""));
    edit(box);
  };
  return { name, cwd: "work", env, files: ["data", "requests.json"], teardown: closeService, mask: portMask,
    setup: async (box) => {
      box.write("work/.keep", "");
      cppContracts(box);
      seed(box, [seededRun(box, { ...WINDOW, ...run })]);
      box.url = await service(box, { [VERIFY("12")]: [200, {}] });
    },
    steps: [
      { argv: ["inject", "apply", "--project", "../repo", "--rule", "contract-wrap"] },
      ...argvs.map((argv) => ({ argv: (box) => { prepare(box); return ["tests", argv[0], "r-1", ...argv.slice(1)]; } })),
    ] };
}
const REPORTS = [["report"], ["report", "--json"], ["report", "--markdown"]];
/** flag with the address of the stand-in for Revisor. */
const flagStep = (...rest) => ({ argv: (box) => ["tests", "flag", "r-1", "--pr", "12", "--revisor-url", box.url, ...rest] });
const contractFlag = (name, options) => {
  const item = contractSteps(name, [["report"]], options);
  return { ...item, steps: [...item.steps, flagStep("--json"), flagStep()] };
};
const editManifest = (value) => (box) => box.write("repo/augur.contracts.json", value);
/** What is still wrapped, plus one contract that was declared after `inject apply`. */
const laterContract = editManifest(cppManifest([...WRAPPED, cppContract("C-4", "nowhere"), cppContract("C-5", "area", { file: "./src/none.cpp", sample: 0.5 })]));

/** A command test that writes the evidence itself, so the window is the real run's. */
function observedByTests(box) {
  cppContracts(box, { records: [command("command observes", ["node", "tools/observe.mjs"])] });
  box.write("repo/tools/observe.mjs", [
    'import { appendFileSync, mkdirSync, readFileSync } from "node:fs";',
    'const ids = Object.fromEntries([...readFileSync("src/shape.cpp", "utf8").matchAll(/ContractSpec\\{"([^"]+)", "([0-9a-f]{8})"/g)].map((hit) => [hit[1], hit[2]]));',
    'mkdirSync("logs", { recursive: true });',
    'const say = (msg, contract, ctx, time) => appendFileSync("logs/app.jsonl", `${JSON.stringify({ time, msg, ctx: { contract, id: ids[contract], ...ctx } })}\\n`);',
    'say("contract observed", "C-1", {}, new Date().toISOString());',
    'say("contract observed", "C-1", {}, new Date(Date.now() - 3600_000).toISOString());',
    'say("contract violated", "C-3", { phase: "post", reason: "負の値" }, new Date().toISOString());',
    "",
  ].join("\n"));
}

/** Seeds runs.sqlite with stored runs. */
function seed(box, runs) {
  const database = new DatabaseSync(join(box.data, "runs.sqlite"));
  database.exec("CREATE TABLE runs (run_id TEXT PRIMARY KEY, repository TEXT NOT NULL, started_at TEXT NOT NULL, data TEXT NOT NULL)");
  for (const run of runs) database.prepare("INSERT INTO runs VALUES (?, ?, ?, ?)").run(run.runId, run.repository, run.startedAt, JSON.stringify(run));
  database.close();
}
const stored = (name, argv, runs) => verb(name, argv, { setup: (box) => { box.repository(); seed(box, runs(box)); } });
const seededRun = (box, overrides = {}) => ({
  runId: "r-1", repository: "Example/Repo", repoPath: box.repo, headSha: "abc", branch: null,
  bundle: { kind: "all", selector: null, testIds: [PASSING, "t-gone"], reason: { [PASSING]: "all", "t-gone": "all" } },
  bus: "local", startedAt: "2026-01-05T00:00:00.000Z", finishedAt: "2026-01-05T00:00:01.000Z", durationMs: 1000,
  results: [{ testId: PASSING, status: "passed", durationMs: 1.5 }, { testId: "t-gone", status: "skipped", durationMs: 0 }],
  summary: { total: 2, passed: 1, failed: 0, skipped: 1, error: 0 }, status: "passed", ...overrides,
});
const seededRuns = (box) => [
  seededRun(box),
  seededRun(box, { runId: "r-2", headSha: "def", status: "failed", startedAt: "2026-01-06T00:00:00.000Z" }),
  seededRun(box, { runId: "r-3", repository: "Example/Other", startedAt: "2026-01-06T00:00:00.000Z" }),
];

export const ported = true; // every case below matches in the C++ edition; CI checks it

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
  verb("run vitest messages cut inside an emoji", ["run", "--bundle", "all", "--json"], { setup: vitest([record()], { exit: 1, ...assertions([{ fullName: "suite works", status: "failed", failureMessages: ["cut \ud83d", "\ude00 rest"] }]) }) }),
  verb("run vitest messages cut inside an emoji among other output", ["run", "--bundle", "all", "--json"], { setup: vitest([record()], { exit: 1, raw: `boot\n${JSON.stringify({ testResults: [{ name: "test/example.test.ts", assertionResults: [{ fullName: "suite works", status: "failed", failureMessages: ["cut \ud83d"] }] }] })}` }) }),
  verb("run names cut inside an emoji", ["run", "--bundle", "all", "--json"], { setup: vitest([record({ name: "cut \ud83d" }), command("argument \ud83d", ["node", "-e", "process.stderr.write(process.argv[1]); process.exit(1)", "x\ud83dy"])], assertions([{ fullName: "cut \ud83d", status: "passed" }])) }),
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
  byNumber("flag by number", [200, [{ number: 11, id: "id-11" }, null, { number: 12, id: "id-12" }]]),
  byNumber("flag by number in a wrapped list", [200, { items: [{ reviewNumber: "012", id: "id-12" }] }], "rv#12"),
  byNumber("flag by number in a label", [200, { data: [{ number: null, label: null, displayId: "PR # Rv#12: x", id: "id-12" }] }], "Rv#12"),
  byNumber("flag by a number without an id", [200, { pullRequests: [{ sequence: 12, id: 12 }, { number: 12, id: "id-12" }] }]),
  byNumber("flag by an unknown number", [200, { items: [] }]),
  byNumber("flag by number when the list fails", [503, {}]),
  flagSteps("flag escapes the pull request", { [VERIFY("a%2Fb%20%E3%81%82")]: [200, {}] }, (box) => ["--pr", "a/b あ", "--revisor-url", `${box.url}/`]),
  flagSteps("flag carries the note", { [VERIFY("12")]: [200, {}] }, (box) => ["--pr", "12", "--revisor-url", box.url, "--json"], { judge: ["--accept", "--by", "neco", "--note", "確認した"] }),
  flagSteps("flag refused with a code and a message", { [VERIFY("12")]: [404, { error: { code: "not_found", message: "no such PR" } }] }, (box) => ["--pr", "12", "--revisor-url", box.url]),
  flagSteps("flag refused with a code", { [VERIFY("12")]: [409, { error: { code: "head_mismatch" } }] }, (box) => ["--pr", "12", "--revisor-url", box.url]),
  flagSteps("flag refused with a message", { [VERIFY("12")]: [400, { error: { message: "bad" } }] }, (box) => ["--pr", "12", "--revisor-url", box.url]),
  flagRaw("flag answered by a page", 404, { "content-type": "text/plain" }, "Not Found"),
  flagRaw("flag answered with nothing", 409, {}, ""),
  flagRaw("flag answered with a broken document", 400, { "content-type": "application/json" }, "\ufeff {\"error\": "),
  flagSteps("flag without a verdict", {}, (box) => ["--pr", "12", "--revisor-url", box.url], { judge: null }),
  flagSteps("flag after a rejection", {}, (box) => ["--pr", "12", "--revisor-url", box.url], { judge: ["--reject", "--by", "neco"] }),
  flagSteps("flag a failed run", {}, (box) => ["--pr", "12", "--revisor-url", box.url], { setup: mixed }),
  flagSteps("flag with nobody listening", {}, () => ["--pr", "12", "--revisor-url", "http://127.0.0.1:9", "--json"]),
  flagSteps("flag by number with nobody listening", {}, () => ["--pr", "#12", "--json"], { env: { AUGUR_REVISOR_URL: "http://127.0.0.1:9" } }),
  flagSteps("flag to something that is not a URL", {}, () => ["--pr", "12", "--revisor-url", "nowhere"]),
  flagSteps("flag to a URL with credentials", {}, () => ["--pr", "12", "--revisor-url", "http://user:pw@127.0.0.1:9"]),
  evidenceSteps("evidence published once", { [SCENARIO]: WORKSPACE, [EVIDENCE]: [201, { evidence: { id: "e-1" } }] }, [["evidence", "--json"], ["evidence"], ["report", "--markdown"], ["report"]]),
  evidenceSteps("evidence rehearsed", { [SCENARIO]: WORKSPACE }, [["evidence", "--dry-run"], ["evidence", "--dry-run", "--json"]]),
  evidenceSteps("evidence without a scenario", { [SCENARIO]: [404, { error: "gone" }] }, [["evidence"]]),
  evidenceSteps("evidence refused", { [SCENARIO]: WORKSPACE, [EVIDENCE]: [403, { error: "not allowed" }] }, [["evidence", "--json"]]),
  evidenceSteps("evidence without an id", { [SCENARIO]: WORKSPACE, [EVIDENCE]: [200, { evidence: null }] }, [["evidence", "--json"]]),
  evidenceSteps("evidence for a use case that is gone", { [SCENARIO]: [200, { workspace: { scenario: { revision: 7 }, useCases: [] } }], [EVIDENCE]: [201, { evidence: { id: "e-1" } }] }, [["evidence", "--json"]]),
  ...[["no workspace", {}], ["a null answer", null], ["a null workspace", { workspace: null }], ["no scenario", { workspace: { useCases: [] } }], ["a null scenario", { workspace: { scenario: null } }], ["no use cases", { workspace: { scenario: { revision: 1 } } }], ["a fractional revision", { workspace: { scenario: { revision: 1.5 }, useCases: [] } }]]
    .map(([name, answer]) => evidenceSteps(`evidence answered with ${name}`, { [SCENARIO]: [200, answer] }, [["evidence", "--json"]])),
  badMapping("a mapping that is not JSON", "{"),
  badMapping("a mapping of the wrong type", []),
  badMapping("an empty mapping", {}),
  badMapping("a mapping full of mistakes", { baseUrl: "nowhere", projectId: "", sourceProjectKey: 1, scenarios: { a: { scenarioId: "", useCaseId: 2, x: 1, y: 2 }, b: "c", d: { useCaseId: null } }, extra: true }),
  evidenceSteps("evidence for another repository", {}, [["evidence", "--repo", "../empty"]]),
  { ...evidenceSteps("evidence without a mapping", {}, [["evidence"]]), setup: (box) => box.repository() },
  stored("runs of a repository", ["runs", "--repo", "Example/Repo", "--json"], seededRuns),
  stored("runs of a head", ["runs", "--head", "abc"], seededRuns),
  stored("runs since a time", ["runs", "--since", "2026-01-05T12:00:00.000Z"], seededRuns),
  stored("runs since something else", ["runs", "--since", "yesterday"], seededRuns),
  stored("runs of an unknown status", ["runs", "--status", "zzz"], seededRuns),
  stored("report with evidence and a missing entry", ["report", "r-1"], (box) => [seededRun(box, { unresolvedUxRefs: ["UX-1", "UX-2"], verdict: { decision: "reject", by: "x", at: "2026-01-06T00:00:00.000Z" } })]),
  stored("report in markdown with evidence", ["report", "r-1", "--markdown"], (box) => [seededRun(box, { evidence: [] })]),
  stored("report of a repository that is gone", ["report", "r-1"], (box) => [seededRun(box, { repoPath: join(box.root, "gone") })]),
  stored("verdict keeps the fields in order", ["verdict", "r-1", "--accept", "--by", "neco", "--json"], (box) => [seededRun(box, { flag: { target: "revisor", pullRequestId: "1", at: "2026-01-06T00:00:00.000Z", outcome: "ok" } })]),
  { name: "handover of report and flag when the contracts are TypeScript", handover: true, setup: async (box) => { scriptContracts(box); box.url = await service(box, { [VERIFY("12")]: [200, {}] }); }, files: ["data", "requests.json"], teardown: closeService, mask: portMask, steps: [
    { argv: ["tests", "run", "--bundle", "all", "--json"] },
    { argv: (box, { previous }) => ["tests", "verdict", (box.runId = JSON.parse(previous).runId), "--accept", "--by", "neco", "--json"] },
    { argv: (box) => ["tests", "report", box.runId] },
    { argv: (box) => ["tests", "flag", box.runId, "--pr", "12", "--revisor-url", box.url] },
  ] },
  verb("report in two formats", ["report", "r-1", "--json", "--markdown"]),
  verb("report without a run", ["report"]),
  { name: "report names the antipatterns", setup: (box) => box.repository({ records: [record({ elegantiaRefs: ["AP01", "AP02"] })] }), steps: [
    { argv: ["tests", "run", "--bundle", "all", "--json"] },
    { argv: (box, context) => ["tests", "report", runIdOf(box, context)] },
  ] },
  verb("verdict without a name", ["verdict", "r-nope", "--accept"]),
  stored("verdict with an empty name", ["verdict", "r-1", "--accept", "--by", ""], seededRuns),
  verb("sweep now", ["sweep", "--json"], { setup: aged }),
  verb("sweep at something else", ["sweep", "--now", "tomorrow"], { setup: aged }),
  verb("sweep without configuration", ["sweep", "--repo", "../empty"]),
  verb("revive text", ["revive", testId("test/example.test.ts", "long gone")], { setup: aged }),
  verb("revive an unknown test", ["revive", "t-nope"]),
  verb("prune a retired file", ["prune", "--apply", "--json"], { setup: retiredFiles, files: ["repo/.augur/tests.jsonl", "repo/test"] }),
  verb("prune preview of a retired file", ["prune"], { setup: retiredFiles, files: ["repo/.augur/tests.jsonl", "repo/test"] }),
  verb("prune a file that is already gone", ["prune", "--apply"], { setup: (box) => { retiredFiles(box); rmSync(join(box.repo, "test", "old b.test.ts")); }, files: ["repo/.augur/tests.jsonl", "repo/test"] }),
  contractSteps("report with contracts on C++ functions", REPORTS),
  contractSteps("report with contracts declared after the injection", REPORTS, { edit: laterContract }),
  contractSteps("report with contracts and a run without milliseconds", [["report", "--json"]], { run: { startedAt: "2026-01-05T00:00:00Z", finishedAt: "2026-01-05T00:00:01Z" } }),
  contractSteps("report with contracts and evidence", [["report"], ["report", "--markdown"]], { run: { evidence: [], unresolvedUxRefs: ["UX-1"] } }),
  contractSteps("report with contracts nobody called", REPORTS, { events: () => [] }),
  contractSteps("report with contracts and no logs", [["report"]], { edit: (box) => rmSync(join(box.repo, "logs"), { recursive: true }) }),
  // The Node edition logs its own contracts there too and would count them as foreign: `edit` starts afresh, and there is one report.
  contractSteps("report with contracts and logs elsewhere", [["report"]], { env: { VESTIGIUM_LOGS_DIR: "../elsewhere" }, edit: (box) => { rmSync(join(box.root, "elsewhere"), { recursive: true, force: true }); box.write("elsewhere/geo.jsonl", box.read("repo/logs/contracts.jsonl")); rmSync(join(box.repo, "logs"), { recursive: true }); } }),
  contractSteps("report with contracts and a file for a log directory", [["report"]], { edit: (box) => { rmSync(join(box.repo, "logs"), { recursive: true }); box.write("repo/logs", "x"); } }),
  contractSteps("report with contracts that are no longer injected", [["report", "--json"]], { edit: (box) => rmSync(join(box.repo, "augur.inject.json")) }),
  contractSteps("report with contracts and a broken injection file", [["report"]], { edit: (box) => box.write("repo/augur.inject.json", "{") }),
  contractSteps("report with contracts and a source that is gone", [["report"]], { edit: (box) => rmSync(join(box.repo, "src", "shape.cpp")) }),
  contractSteps("report with contracts and a predicate that is gone", [["report"]], { edit: (box) => rmSync(join(box.repo, "contracts", "shape.hpp")) }),
  contractSteps("report with an empty contract file", REPORTS, { edit: editManifest(cppManifest([])) }),
  contractFlag("flag with contracts on C++ functions"),
  contractFlag("flag with contracts nobody called", { events: () => [] }),
  contractFlag("flag with an empty contract file", { edit: editManifest(cppManifest([])) }),
  ...[["that is not JSON", "{"], ["that is null", "null"], ["with an unknown field", cppManifest(WRAPPED, { extra: 1 })], ["with an id used twice", cppManifest([WRAPPED[0], WRAPPED[0]])], ["that leaves the project", cppManifest([cppContract("C-1", "area", { file: "../out.cpp" })])]]
    .map(([label, value]) => contractFlag(`report and flag with a contract file ${label}`, { edit: editManifest(value) })),
  { name: "report of a run whose tests called the contracts", cwd: "work", files: ["requests.json"], teardown: closeService, mask: portMask,
    setup: async (box) => { box.write("work/.keep", ""); observedByTests(box); box.url = await service(box, { [VERIFY("12")]: [200, {}] }); },
    steps: [
      { argv: ["inject", "apply", "--project", "../repo", "--rule", "contract-wrap"] },
      { argv: ["tests", "run", "--repo", "../repo", "--bundle", "all", "--json"] },
      { argv: (box, { previous }) => ["tests", "verdict", (box.runId = JSON.parse(previous).runId), "--reject", "--by", "neco", "--json"] },
      ...REPORTS.map((argv) => ({ argv: (box) => ["tests", "report", box.runId, ...argv.slice(1)] })),
      { argv: (box) => ["tests", "flag", box.runId, "--pr", "12", "--revisor-url", box.url] },
    ] },
  { ...contractFlag("handover of report and flag when one contract of several is TypeScript", { edit: (box) => {
    box.write("repo/src/area.ts", "export function area(size: number): number {\n  return size * size;\n}\n");
    box.write("repo/contracts/area.contract.ts", "export default { pre: (size: number) => size >= 0 };\n");
    box.write("repo/augur.contracts.json", cppManifest([...WRAPPED, cppContract("C-TS", "area", { file: "src/area.ts", module: "contracts/area.contract.ts" })]));
  } }), handover: true },
  verb("flag without a pull request", ["flag", "r-nope"]),
  verb("evidence of an unknown run", ["evidence", "r-nope"]),
];
