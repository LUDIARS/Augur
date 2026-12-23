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
  review("runtime surface", reviewRequest()),
  review("no runtime surface", reviewRequest({}, { runtimeSurfaces: [], kinds: ["code"] })),
  review("documentation only", reviewRequest({}, { docsOnly: true, kinds: ["docs"], runtimeSurfaces: [] })),
  review("null title and no cases", reviewRequest({ pullRequest: { number: 1, title: null }, testCases: [] })),
  review("empty input", ""),
  review("array input", "[]"),
  review("unsupported version", reviewRequest({ version: 2 })),
  review("missing field", reviewRequest({ stageIds: undefined })),
  review("wrong nested type", reviewRequest({}, { changedFiles: "4" })),
];
