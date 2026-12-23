// plan and review-plan. The golden requests of test/golden are replayed as --request documents.
import { readdirSync, readFileSync } from "node:fs";
import { join } from "node:path";
import { augurRoot } from "../lib/sandbox.mjs";

const goldenDirectory = join(augurRoot, "test", "golden", "cases");
const golden = readdirSync(goldenDirectory).filter((name) => name.endsWith(".json")).sort();
const requestOf = (file) => JSON.stringify(JSON.parse(readFileSync(join(goldenDirectory, file), "utf8")).request);

function changedRepository(box) {
  box.write("repo/src/feature.ts", "export const one = 1;\n");
  box.write("repo/src/netcode/sync.ts", "export const tick = 60;\n");
  box.repository();
  box.write("repo/src/feature.ts", "export const one = 1;\nexport const two = 2;\n");
  box.write("repo/src/netcode/sync.ts", "export const tick = 30;\n");
  box.write("repo/src/日本語.ts", "export {};\n");
}

const reviewRequest = (overrides = {}, profile = {}) => JSON.stringify({
  version: 1,
  repository: "Example/Repo",
  pullRequest: { number: 12, title: "Change the ledger" },
  changeProfile: { kinds: ["code", "test"], changedFiles: 4, changedLines: 120, docsOnly: false, touchesSpec: false, runtimeSurfaces: ["ui"], ...profile },
  stages: [
    { id: "leakage_scan", run: true, reason: "always" },
    { id: "test", run: true, reason: "code changed" },
    { id: "runtime_smoke", run: true },
    { id: "spec_requirements", run: true },
  ],
  testCases: [
    { name: "smoke", kinds: ["code"], runtime: true, always: false },
    { name: "always", always: true },
    { name: "docs", kinds: ["docs"] },
  ],
  stageIds: ["leakage_scan", "test", "runtime_smoke", "spec_requirements"],
  ...overrides,
});

const review = (name, stdin) => ({ name: `review-plan ${name}`, argv: ["review-plan", "--json"], stdin, setup: (box) => box.repository() });
const plan = (name, argv, extra = {}) => ({ name: `plan ${name}`, argv: ["plan", ...argv], setup: changedRepository, ...extra });

const manifest = (content) => (box) => {
  box.write("repo/package.json", content);
  box.commit();
};
const target = (metric, threshold, unit, extra = {}) => ({ metric, threshold, unit, ...extra });
const signal = (type, name, value, unit, extra = {}) => ({ type, name, value, unit, ...extra });
const request = (name, body, argv = ["--json"]) => plan(`request ${name}`, ["--request", "-", ...argv], { stdin: JSON.stringify(body) });
const performance = { kind: "performance", description: "Everything feels instant." };

// Budgets, exemptions and measurements that reach every way a budget can be resolved.
const budgets = {
  objective: performance,
  project: { domain: "web", frameworks: ["react"], testRunners: ["vitest", "playwright"] },
  coverage: { format: "lcov", content: "TN:" },
  runtimeSignals: [
    signal("api_latency", "search p95", 142.5, "ms", { percentile: 95, scope: "/search", source: "k6" }),
    signal("api_latency", "login", 4000, " MS ", { scope: "/LOGIN" }),
    signal("custom", "Frame_Time in the ÉCOLE tour", 33.4, "ms", { scope: "école" }),
    signal("memory", "heap", 1e21, "bytes"),
    signal("api_latency", "p50", 900, "ms", { percentile: 50 }),
  ],
  experienceGoals: [
    {
      quality: "responsiveness",
      targets: [target("api_latency", 100, "ms", { percentile: 95 }), target("api_latency", 50, "ms", { scope: "/login" })],
      exemptions: [
        { scope: "auth (login, registration)", reason: "Logging in may take a while.", relaxedTarget: target("api_latency", 3000, "ms") },
        { scope: "reports", reason: "Batch work.", proposedBy: "caller" },
      ],
    },
    { quality: "smoothness", exemptions: [{ scope: "ÉCOLE", reason: "A demo.", relaxedTarget: target("frame_time", 33.3, "ms", { scope: "École" }) }] },
    { quality: "feedback", exemptions: [{ scope: "sync", reason: "Runs behind.", proposedBy: "llm" }] },
    { quality: "custom" },
  ],
};
const landing = {
  objective: { kind: "new_feature", description: "Protect player actions.", desiredOutcome: "Nobody cheats." },
  project: { testRunners: ["vitest"] },
  change: {
    changedFiles: ["src/player.ts", "test/player.ts", "src/player.spec.mts", "src/latest.ts"],
    diff: "diff --git a/src/player.ts b/src/player.ts\n+++ b/src/player.ts\ndiff --git a/a b/b with space\n+++ b/carriage\r\ndiff --git a/x y b/no\n+++ /dev/null\n",
  },
  focusedTesting: {
    source: "anatomia",
    domains: [{
      domain: "player-actions", priority: "medium", risks: ["state_transition", "boundary"], inferredRisks: ["boundary"],
      targets: [
        { symbol: "apply", file: "src/player.ts", line: 4, variables: [{ name: "input", kind: "parameter", priority: "critical" }, { name: "Input", kind: "field", priority: "low" }] },
        { symbol: "undo", file: "src/a.ts", line: 9, variables: [] },
      ],
    }],
  },
  anatomiaDomains: [
    { name: "session", layer: "program", files: ["src/z.ts", "src/a.ts"], membership: { src: true, tests: false } },
    { name: "Storage", layer: "program", membership: { src: true, tests: true } },
    { name: "export", layer: "business", membership: { src: true, tests: false } },
  ],
};
const duplicated = (domains) => ({ objective: performance, anatomiaDomains: domains });

export const ported = true; // every case below matches in the C++ edition

export default [
  ...golden.flatMap((file) => [
    { name: `golden ${file} json`, argv: ["plan", "--request", "-", "--json"], stdin: requestOf(file), setup: (box) => box.repository() },
    { name: `golden ${file} text`, argv: ["plan", "--request", "-"], stdin: requestOf(file), setup: (box) => box.repository() },
  ]),
  plan("from the working tree", ["--kind", "bug_fix", "--json", "Ledger loses a line"]),
  plan("as text", ["--kind", "new_feature", "--description", "Add a ledger", "--outcome", "Lines are kept"]),
  plan("without git", ["--no-git", "--kind", "performance", "--json", "Slow list"]),
  plan("with a failure log on stdin", ["--kind", "regression", "--failure-log", "-", "--failure-command", "npm test", "--failure-exit", "1", "--json", "x"], { stdin: "Error: desync at tick 42\n    at sync (src/netcode/sync.ts:1:1)\n" }),
  plan("with quality goals", ["--kind", "refactor", "--quality", "speed", "--quality", "safety", "--json", "x"]),
  plan("with a base that does not exist", ["--kind", "refactor", "--base", "nope", "--json", "x"]),
  plan("into a file", ["--kind", "refactor", "--no-git", "--out", "plan.txt", "x"], { files: ["repo/plan.txt"] }),
  plan("unknown kind", ["--kind", "zzz", "x"]),
  plan("no description", ["--kind", "refactor"]),
  plan("request with gathering flags", ["--request", "-", "--no-git"], { stdin: "{}" }),
  plan("request that is not JSON", ["--request", "-"], { stdin: "{" }),
  plan("request without an objective", ["--request", "-"], { stdin: "{}" }),
  plan("request with a wrong type", ["--request", "-"], { stdin: JSON.stringify({ objective: { kind: "bug_fix", description: 3 } }) }),
  plan("request file missing", ["--request", "missing.json"]),
  plan("request with an empty name", ["--request", ""]),
  plan("into an empty name", ["--kind", "refactor", "--no-git", "--out", "", "x"]),
  plan("request that is a folder", ["--request", "src"]),
  plan("request that is null", ["--request", "-"], { stdin: "null" }),
  request("with budgets, exemptions and measurements", budgets),
  request("with budgets as text", budgets, []),
  request("with focused and landing domains", landing),
  request("with focused and landing domains as text", landing, []),
  request("with a landing domain twice", duplicated([1, 2].map(() => ({ name: "a", layer: "program", membership: { src: true, tests: true } })))),
  request("with no landing domain", duplicated([])),
  request("with a contradicting failure", { objective: { kind: "stability", description: "x" }, failure: { command: "npm test", exitCode: 0, stderr: "\n boom \nmore", stackTrace: "Error\n  at f (a.ts:1)\n" } }),
  plan("with every signal file", ["--kind", "performance", "--signals", "signals.json", "--goals", "goals.json", "--quality", "startup_readiness", "--quality", "custom", "--coverage", "lcov.info", "--project", "project.json", "--domain", "game", "--base", "HEAD", "--json", "x"], {
    setup: (box) => {
      changedRepository(box);
      box.write("repo/signals.json", budgets.runtimeSignals);
      box.write("repo/goals.json", budgets.experienceGoals);
      box.write("repo/lcov.info", "TN:\n");
      box.write("repo/project.json", { name: "p", domain: "web", testRunners: ["jest"], unknown: 1 });
    },
  }),
  plan("with unreadable signal files", ["--signals", "a.json", "--goals", "b.json", "--coverage", "c.json", "--project", "d.json", "--failure-log", "e.txt", "--json", "x"]),
  plan("with signal files that are not JSON", ["--signals", "bad.json", "--goals", "bad.json", "--project", "bad.json", "--no-git", "x"], { setup: (box) => { box.repository(); box.write("repo/bad.json", "{oops"); } }),
  plan("with signal files of the wrong shape", ["--signals", "one.json", "--goals", "one.json", "--project", "one.json", "--no-git", "--json", "x"], { setup: (box) => { box.repository(); box.write("repo/one.json", "3"); } }),
  plan("with a wrong signal inside", ["--signals", "one.json", "--no-git", "x"], { setup: (box) => { box.repository(); box.write("repo/one.json", [{ type: "cpu" }]); } }),
  plan("unknown domain", ["--domain", "zzz", "x"]),
  plan("unknown quality", ["--quality", "zzz", "--no-git", "x"]),
  plan("two descriptions", ["one", "two"]),
  plan("description twice", ["--description", "one", "two"]),
  plan("blank description", ["--description", " \u3000 "]),
  plan("base that looks like an option", ["--base", "-o", "x"]),
  plan("unknown option", ["--kidn", "bug_fix", "x"]),
  ...["", " 1 ", "0x10", "1e3", "+1", "-", "1.0"].map((value) => plan(`failure exit '${value}'`, ["--no-git", "--failure-exit", value, "x"])),
  ...["-007", "-0", "00", "99999999999999999999", "9".repeat(400)].map((value) => plan(`failure exit ${value.slice(0, 24)}`, ["--no-git", "--failure-exit", value, "--failure-command", "make", "x"])),
  plan("into a folder that does not exist", ["--no-git", "--out", "missing/plan.txt", "x"]),
  plan("outside a git repository", ["--json", "x"], { cwd: "logs", setup: (box) => box.repository(), mask: [[/(without change signals: )[\s\S]+$/, "$1<GIT USAGE>"]] }),
  plan("without git installed", ["--json", "x"], { env: { PATH: "/nonexistent" } }),
  // git quotes the name, so it no longer reads as a test file. Recorded as it is today.
  plan("with a changed file whose name is not ASCII", ["--kind", "regression", "--json", "x"], {
    setup: (box) => {
      box.write("repo/src/検索.test.ts", "export {};\n");
      box.repository();
      box.write("repo/src/検索.test.ts", "export const one = 1;\n");
    },
  }),
  plan("with a clean working tree", ["--json", "x"], { setup: (box) => box.repository() }),
  plan("with a diff over one megabyte", ["--json", "x"], { setup: (box) => { box.repository(); box.write("repo/test/command.txt", "0123456789abcde\n".repeat(80_000)); } }),
  plan("with package.json", ["--no-git", "--json", "x"], { setup: manifest({ name: "demo", packageManager: "pnpm@9.1.0", devDependencies: { "@playwright/test": "1", playwright: "1", vitest: "3" }, dependencies: { jest: "1" } }) }),
  plan("with package.json that names nothing useful", ["--no-git", "--json", "x"], { setup: manifest({ name: 3, packageManager: "@9", dependencies: ["vitest"] }) }),
  plan("with package.json that is not JSON", ["--no-git", "--json", "x"], { setup: manifest("{") }),
  plan("with package.json that is null", ["--no-git", "x"], { setup: manifest("null") }),
  plan("with package.json that is a list", ["--no-git", "--json", "x"], { setup: manifest("[]") }),
  plan("with package.json that is a folder", ["--no-git", "x"], { setup: (box) => { box.repository(); box.write("repo/package.json/a", "a"); } }),
  review("runtime surface", reviewRequest()),
  review("no runtime surface", reviewRequest({}, { runtimeSurfaces: [], kinds: ["code"] })),
  review("documentation only", reviewRequest({}, { docsOnly: true, kinds: ["docs"], runtimeSurfaces: [] })),
  review("null title and no cases", reviewRequest({ pullRequest: { number: 1, title: null }, testCases: [] })),
  review("empty input", ""),
  review("array input", "[]"),
  review("unsupported version", reviewRequest({ version: 2 })),
  review("missing field", reviewRequest({ stageIds: undefined })),
  review("asset change without kinds", reviewRequest({ stageIds: ["anatomia_code_analysis", "security_review", "leakage_scan"] }, { kinds: [], runtimeSurfaces: [] })),
  review("documentation with analysis stages", reviewRequest({ stageIds: ["security_review", "anatomia_code_analysis"] }, { docsOnly: true, kinds: ["docs", "asset"], runtimeSurfaces: ["ui", "other"] })),
  review("cases in every combination", reviewRequest({ testCases: [undefined, null, [], ["code"], ["docs"]].flatMap((kinds, index) => [true, false].flatMap((runtime) => [true, false].map((always) => ({ name: `${index}-${runtime}-${always}`, kinds, runtime, always })))) }, { counts: { code: 2 } })),
  review("fractional version", reviewRequest({ version: 1.5 })),
  review("wrong count", reviewRequest({}, { counts: { code: "2" } })),
  ...[true, false, undefined, "true"].map((dependencyOnly) =>
    review(`generated files with dependencyOnly ${JSON.stringify(dependencyOnly)}`,
      reviewRequest({ stageIds: ["security_review", "anatomia_code_analysis"] }, { kinds: ["generated"], runtimeSurfaces: [], dependencyOnly }))),
  review("wrong nested type", reviewRequest({}, { changedFiles: "4" })),
];
