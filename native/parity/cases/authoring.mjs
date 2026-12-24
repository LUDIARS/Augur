// tests plan / author / register / latency: the commands that talk to Anatomia, Claude and
// running services, and what they put into the registry.
import { readFileSync, symlinkSync } from "node:fs";
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { augurRoot, record, testId } from "../lib/sandbox.mjs";
import { closeService, portMask, service } from "../lib/service.mjs";

const fixture = (name) => JSON.parse(readFileSync(join(augurRoot, "test", "tests", "fixtures", "anatomia", name), "utf8"));
/** The recorded pr-review, reduced to its first functions: without `impact`, Augur starts Anatomia once per anchor. */
function smallReview() {
  const review = fixture("pr-review.json");
  const keep = new Set(review.diff.anchors.all.slice(0, 5));
  const kept = (anchor) => keep.has(anchor);
  for (const key of ["added", "changed", "all"]) review.diff.anchors[key] = review.diff.anchors[key].filter(kept);
  for (const file of review.diff.files) for (const key of ["added", "changed", "removed"]) file[key] = file[key].filter((item) => kept(item.anchor));
  for (const domain of review.domain.targetDomains) domain.changedAnchors = domain.changedAnchors.filter(kept);
  review.domain.dualLayer.unclassifiedAnchors = review.domain.dualLayer.unclassifiedAnchors.filter(kept);
  review.quality.changedFunctions = review.quality.changedFunctions.filter((item) => kept(item.anchor));
  return review;
}
const files = ["repo/.augur/tests.jsonl", "data", "Anatomia/calls.jsonl"];
export const ported = true; // every case below matches in the C++ edition; CI checks it

function analysed(box) {
  box.repository();
  box.anatomia({
    "pr-review": smallReview(),
    "domains program": fixture("domains-program.json"),
    callers: fixture("callers.json"),
    find: { hits: [] },
    where: { hits: [] },
    entrypoints: { entries: [] },
  });
}

const tests = (name, argv, extra = {}) => ({ name, argv: ["tests", ...argv], setup: analysed, files, ...extra });


// --- a small analysis, so that each case can change the one fact it is about ---

const changed = (anchor, name, line, signature) => ({ anchor, name, line, ...(signature === undefined ? {} : { signature }) });
const metric = (anchor, fanIn = 0, cyclomatic = 1) => ({ anchor, cyclomatic, fanIn, fanOut: 0 });
function analysis({ files: paths = [{ path: "src/example.ts", changed: [changed("b1", "calculate", 10, "function calculate(value: number, mode = 'fast'): number")] }], functions, violations = [], unclassified = [], head = "a".repeat(40), ...extra } = {}) {
  const list = paths.map((file) => ({ status: "modified", added: [], changed: [], removed: [], ...file }));
  const anchors = (key) => list.flatMap((file) => file[key].map((item) => item.anchor)).filter((anchor) => anchor !== null);
  const all = [...anchors("added"), ...anchors("changed")];
  return {
    temporary: true,
    diff: { available: true, head, files: list, anchors: { added: anchors("added"), changed: anchors("changed"), all } },
    domain: { targetDomains: [{ name: "feature", changedAnchors: all }], dualLayer: { unclassifiedAnchors: unclassified } },
    quality: { changedFunctions: functions ?? all.map((anchor) => metric(anchor)) },
    architecture: { changedViolations: violations },
    ...extra,
  };
}
const module = (layer, moduleId, ...paths) => ({ moduleId, layer, files: paths });
const program = (...modules) => ({ modules, totals: { unclassifiedModules: 0 } });
const hit = (anchor, name = "calculate", filePath = "src/example.ts", extra = {}) => ({ name, signature: `function ${name}(): void`, filePath, startLine: 10, endLine: 12, anchor, fanIn: 0, fanOut: 0, ...extra });
const route = (symbol, path, line, reasons, classes = ["http-route"]) => ({ id: `r-${symbol}`, classes, symbol: { anchor: `r-${symbol}`, name: symbol, path, line }, ...(reasons === undefined ? {} : { reasons }) });
const source = module("domain-logic", "src", "src/example.ts", "src/other.ts", "src/server.ts");

/** The usual repository with these Anatomia answers and an analysis file next to it. */
function world(box, { review = analysis(), answers = {}, repository = {}, write = {} } = {}) {
  box.repository(repository);
  box.anatomia({ "domains program": program(source), callers: { hits: [] }, find: { hits: [] }, where: { landings: [] }, entrypoints: { entries: [] }, "pr-review": review, ...answers });
  box.write("analysis.json", review);
  for (const [path, content] of Object.entries(write)) box.write(path, content);
}
const planned = (name, options, argv = ["--json"], extra = {}) => tests(`plan ${name}`, ["plan", "--analysis", "../analysis.json", ...argv], { setup: (box) => world(box, options), ...extra });

// --- incidents ---

const problem = (front, content = "Observed twice in production.\n") => `---\n${front}\n---\n${content}`;
const incident = (name, text, options = {}, argv = ["--json"]) => tests(`incident ${name}`, ["plan", "--incident", "../incident", ...argv], { setup: (box) => { world(box, options); box.write("incident", text); } });
const lines = (...items) => `${items.map((item) => JSON.stringify(item)).join("\n")}\n`;
const found = { find: { hits: [hit("b1"), hit("b2", "calculate", "src/other.ts"), hit(null)] } };

const RUN = "r-20260101000000000-0a1b2c3d";
function storedRun(box, results) {
  const at = "2026-01-01T00:00:00.000Z";
  const count = (status) => results.filter((result) => result.status === status).length;
  const run = {
    runId: RUN, repository: "Example/Repo", repoPath: "/repo", headSha: "b".repeat(40), branch: null,
    bundle: { kind: "all", selector: null, testIds: results.map((result) => result.testId), reason: {} },
    bus: "local", startedAt: at, finishedAt: at, durationMs: 1, results,
    summary: { total: results.length, passed: count("passed"), failed: count("failed"), skipped: 0, error: count("error") }, status: "failed",
  };
  const database = new DatabaseSync(join(box.data, "runs.sqlite"));
  database.exec("CREATE TABLE runs (run_id TEXT PRIMARY KEY, repository TEXT NOT NULL, started_at TEXT NOT NULL, data TEXT NOT NULL)");
  database.prepare("INSERT INTO runs VALUES (?, ?, ?, ?)").run(RUN, run.repository, at, JSON.stringify(run));
  database.close();
}
const failedRun = (name, results, argv = ["--json"], incidentId = RUN) => tests(`incident ${name}`, ["plan", "--incident", `run:${incidentId}`, ...argv], { setup: (box) => { world(box); storedRun(box, results); } });

// --- running services ---

const catalog = (...services) => `services:\n${services.map(([code, port]) => `  - code: ${code}\n${port === undefined ? "" : `    port: ${port}\n`}`).join("")}`;
const routes = { entrypoints: { entries: [
  route("health", "src/server.ts", 1, ["GET /v1/health → health() in src/server.ts"]),
  route("admin", "src/server.ts", 2, ["ALL /v1/admin → admin()"]),
  route("create", "src/server.ts", 3, ["POST /v1/items → create()"]),
] } };
const okay = [200, { ok: true }];
const timings = [[/("p95Ms"|"maxMs"): [\d.]+/g, "$1: <MS>"], [/p95 [\d.]+ms( max [\d.]+ms| exceeds)/g, "p95 <MS>$1"], [/ max [\d.]+ms/g, " max <MS>"]];
/** `tests latency` against a service on loopback; it answers `replies` and 404 for the rest. */
const measured = (name, replies, argv = [], options = {}) => tests(`latency ${name}`, ["latency", "--iterations", "3", ...argv], {
  setup: async (box) => {
    const url = await service(box, replies);
    // service() answers at once; hold each request back when the case needs a slow one.
    if (options.slow !== undefined) {
      const [answer] = box.server.listeners("request");
      box.server.removeListener("request", answer);
      box.server.on("request", (request, response) => setTimeout(answer, options.slow, request, response));
    }
    world(box, { answers: routes, ...options });
    box.write("repo/excubitor.catalog.yaml", catalog(["example", new URL(url).port]));
  },
  teardown: closeService,
  mask: [...portMask, ...timings],
});
const elegantia = (name, reply, options = {}, argv = ["--json"]) => planned(`with Elegantia ${name}`, {}, argv, {
  setup: async (box) => {
    const url = await service(box, { "GET /api/antipatterns": reply });
    world(box, { answers: routes, ...options });
    box.write("Elegantia/excubitor.catalog.yaml", catalog(["elegantia", new URL(url).port]));
  },
  teardown: closeService,
  mask: portMask,
});
const budget = (threshold, extra = {}) => ({ metric: "api_latency", threshold, unit: "ms", ...extra });

// --- plans that are already stored ---

const PLAN = "plan_0123456789ABCDEFGHJKMNPQRS";
const target = (overrides = {}, brief = {}) => ({
  key: "assurance:b1", kind: "assurance", priority: "medium", domains: { business: ["feature"], program: ["domain-logic:src"] },
  anchors: ["b1"], impacted: [], file: "test/generated.test.ts", runner: "vitest", runtime: false, ...overrides,
  brief: {
    title: "Assurance: calculate", purpose: "Prove calculate.", subject: { symbol: "calculate", file: "src/example.ts", line: 12 },
    risks: ["contract"], exemplars: [], mustAssert: ["return value"], mustNot: ["network", "real database", "sleep"], ...brief,
  },
});
const incidentBrief = { incident: { log: "log", failure: "failed", expectedAfterFix: "passes" } };
const planOf = (targets, extra = {}) => ({ planId: PLAN, repository: "Example/Repo", headSha: "a".repeat(40), source: { type: "pr", ref: "1" }, status: "ready", blockers: [], targets, dropped: [], quota: {}, ...extra });
const stored = (plan, extra = {}) => ({ kind: "test-plan", planId: PLAN, createdAt: "2026-01-01T00:00:00.000Z", repoPath: ".", plan, ...extra });
const EXAMPLE = Array.from({ length: 60 }, (_, index) => `// line ${index + 1}`).join("\n");
function withPlan(box, targets, { write = {}, plan = {}, repository } = {}) {
  world(box, { repository, write: { "repo/src/example.ts": EXAMPLE, ...write } });
  box.write(`data/test-plans/${PLAN}.json`, stored(planOf(targets, plan)));
}
const fromPlan = (name, targets, options, argv = ["--json"]) => tests(`register from a plan: ${name}`, ["register", "--from-plan", PLAN, ...argv], { setup: (box) => withPlan(box, targets, options) });

/** `author --author claude-cli` with a stand-in that answers `response`; vitest reports `reported` for the new file. */
const written = [...files, "repo/test", "repo/src", "bin/claude-calls.jsonl"];
const authored = (name, response, { targets = [target()], reported = "passed", argv = ["--json"], ...options } = {}, extra = {}) => tests(`claude ${name}`, ["author", "--plan", PLAN, "--author", "claude-cli", ...argv], {
  setup: (box) => {
    withPlan(box, targets, options);
    box.claude(response);
    const results = (file) => targets.filter((item) => item.file === file).map((item) => ({ fullName: item.brief.title, title: item.brief.title, status: reported, duration: 1, failureMessages: reported === "failed" ? ["expected 2"] : [] }));
    box.fakeVitest({ exit: reported === "failed" ? 1 : 0, files: [...new Set(targets.map((item) => item.file))].map((file) => ({ name: file, status: reported, assertionResults: results(file) })) });
    if (options.before) options.before(box);
  },
  files: written,
  ...extra,
});
const worktree = [[/augur-before-\w+/g, "augur-before-<ID>"]];
/** The commit before the fix, where the new test reports `status`. */
const beforeFix = (name, status, argv = ["--json"]) => {
  const report = (outcome) => ({ exit: outcome === "failed" ? 1 : 0, files: [{ name: "test/generated.test.ts", status: outcome, assertionResults: [{ fullName: "Assurance: calculate", title: "Assurance: calculate", status: outcome, duration: 1, failureMessages: outcome === "failed" ? ["expected 2"] : [] }] }] });
  return authored(name, { body: BODY }, {
    targets: [target({ kind: "regression", key: "regression:b1" }, incidentBrief)],
    before: (box) => { box.fakeVitest(report(status)); box.commit("before the fix"); box.fakeVitest(report("passed")); },
  }, { argv: (box) => ["tests", "author", "--plan", PLAN, "--author", "claude-cli", "--before", box.git("rev-parse", "HEAD"), ...argv], mask: worktree });
};
const BODY = 'describe("Assurance: calculate", () => { it("adds one", () => {}); });';

export default [
  tests("register a new test", ["register", "--file", "test/example.test.ts", "--name", "suite new", "--runner", "vitest", "--program", "domain-logic/example", "--business", "feature", "--anchor", "b", "--anchor", "a", "--ux", "scenario:1", "--json"], { setup: (box) => box.repository() }),
  tests("register keeps history", ["register", "--file", "test/example.test.ts", "--name", "suite works", "--runner", "vitest", "--program", "other", "--always"], { setup: (box) => box.repository() }),
  tests("register without a program", ["register", "--file", "test/example.test.ts", "--name", "x", "--runner", "vitest"], { setup: (box) => box.repository() }),
  tests("register an unknown runner", ["register", "--file", "test/example.test.ts", "--name", "x", "--runner", "jest", "--program", "p"], { setup: (box) => box.repository() }),
  tests("register a missing file", ["register", "--file", "test/none.ts", "--name", "x", "--runner", "vitest", "--program", "p"], { setup: (box) => box.repository() }),
  tests("register outside the repository", ["register", "--file", "../x.ts", "--name", "x", "--runner", "vitest", "--program", "p"], { setup: (box) => box.repository() }),
  tests("plan from an analysis run", ["plan", "--analyze", "--json"]),
  tests("plan from an analysis run without impact", ["plan", "--analyze", "--no-impact", "--pr", "12"]),
  tests("plan from an analysis file", ["plan", "--analysis", "../analysis.json", "--json"], { setup: (box) => { analysed(box); box.write("analysis.json", smallReview()); } }),
  tests("plan needs one source", ["plan"]),
  tests("plan from an analysis run that lists the callers", ["plan", "--analyze", "--json"], { setup: (box) => { const review = analysis({ functions: [metric("b1", 2)] }); world(box, { review: { ...review, impact: { callerDepth: 2, callers: { b1: ["z9", "b1", "c3"] } } } }); } }),
  tests("plan from an analysis run that lists the callers of another depth", ["plan", "--analyze", "--json"], { setup: (box) => { const review = analysis({ functions: [metric("b1", 2)] }); world(box, { review: { ...review, impact: { callerDepth: 1, callers: { b1: ["z9"] } } }, answers: { callers: { hits: [hit("c3"), hit("b1")] } } }); } }),
  tests("plan rejects two sources", ["plan", "--analyze", "--analysis", "x.json"]),
  tests("plan rejects an incident with an analysis", ["plan", "--analyze", "--incident", "x.json"]),
  tests("plan without Anatomia", ["plan", "--analyze"], { setup: (box) => box.repository() }),
  tests("plan when Anatomia fails", ["plan", "--analyze"], { setup: (box) => { box.repository(); box.anatomia({}); } }),
  tests("author needs a plan", ["author"]),
  tests("author with an unknown plan", ["author", "--plan", "plan_00000000000000000000000000"]),
  tests("author with a malformed plan id", ["author", "--plan", "nope"]),
  { name: "plan, then briefs for a session", setup: analysed, files, steps: [
    { argv: ["tests", "plan", "--analyze", "--json"] },
    { argv: (_box, { previous }) => ["tests", "author", "--plan", JSON.parse(previous).planId, "--json"] },
  ] },
  tests("latency without a service", ["latency", "--json"]),
  tests("latency rejects a zero", ["latency", "--iterations", "0"]),

  // --- plan: what the analysis file may hold ---
  planned("without the analysis file", {}, [], { setup: (box) => { world(box); box.write("analysis.json", "{"); } }),
  tests("plan with a missing analysis file", ["plan", "--analysis", "../none.json"], { setup: (box) => world(box) }),
  planned("from something else", { review: [] }, []),
  planned("from a broken analysis", { review: {
    temporary: "yes", diff: { available: 1, files: [{ path: "a", status: "moved", added: [{ anchor: 1, name: "x", line: 1.5 }], changed: [{ line: -1 }] }, {}], anchors: {} },
    domain: { targetDomains: [{}] }, quality: { changedFunctions: [{ anchor: "a", cyclomatic: -1, fanIn: "1" }] },
  } }, []),
  planned("from an analysis without a diff", { review: { ...analysis(), diff: { ...analysis().diff, available: false } } }, []),
  planned("blocked by unclassified anchors", { review: analysis({ unclassified: ["z", "a"] }) }),
  planned("blocked, as text", { review: analysis({ unclassified: ["z"] }) }, ["--pr", "7", "--base", "main"]),
  planned("with nothing changed", { review: analysis({ files: [] }) }, []),
  planned("keeps unknown fields in the analysis digest", { review: analysis({ zeta: 1, alpha: { b: 1e21, a: 0.1 }, "10": "x" }) }),
  planned("outside every program domain", { answers: { "domains program": program(module(null, "src", "src/example.ts")) } }, []),
  planned("without a head in the analysis", { review: analysis({ head: null }) }),
  planned("without a head in a packed repository", { review: analysis({ head: null }) }, ["--json"], { setup: (box) => { world(box, { review: analysis({ head: null }) }); box.git("pack-refs", "--all"); } }),
  tests("plan names the base when there is no pull request", ["plan", "--analyze", "--base", "main", "--json"], { setup: (box) => world(box) }),
  planned("outside a repository", {}, [], { cwd: "data" }),

  // --- plan: priority, risk, placement ---
  planned("scores every fact", {
    review: analysis({
      files: [
        { path: "src/example.ts", added: [changed("n1", "added", 3)], changed: [changed("b1", "calculate", 10), changed(null, "anonymous", 1), changed("c1", "complex", 20, "complex()")] },
        { path: ".\\src\\other.ts", changed: [changed("e1", "entry", 5, "entry(a: string, b = 1, { c }, ...rest)")] },
      ],
      functions: [metric("n1", 2, 5), metric("b1", 5, 10), metric("c1", 0, 9), metric("e1", 1, 1)],
      violations: [{ severity: "error", locations: [{ anchor: "b1" }] }, { severity: "warning", locations: [{ anchor: "c1" }] }],
      focusedTesting: { domains: [
        { targets: [{ symbol: "calculate" }], risks: ["state_transition", "boundary", "unknown", 3], inferredRisks: ["concurrency"] },
        { targets: [{ file: "./src/other.ts" }, "x"], risks: ["authorization", "memory_safety"] }, "x",
      ] },
      entries: [{ anchor: "e1", nearestEntries: [{ hops: 3 }, { depth: 1 }] }, { anchor: "c1", distance: 2 }, { anchor: "n1", distance: "1" }],
    }),
    answers: { callers: { hits: [hit("k2"), hit("k1"), hit("b1"), hit(null)] } },
    repository: { quota: { domains: { feature: { priority: "critical" } } } },
  }),
  planned("a bug fix also gets regressions", { review: analysis({ title: "Fixes the total", pr: { body: "none" } }) }),
  planned("adds guardrails for experience goals", { review: analysis({
    files: [{ path: "src/example.ts", changed: [changed("b1", "calculate", 10)] }, { path: "src/other.ts", changed: [changed("b2", "other", 1, "other()")] }],
    experienceGoals: [{ quality: "responsiveness", targets: [{ metric: "api_latency", threshold: 20, unit: "ms", percentile: 95 }, { metric: "input_latency", threshold: 100, unit: "ms" }] }],
    project: { kind: "web" }, title: "fix",
  }), repository: { records: [record({ anchors: ["b1"] })] } }),
  planned("refuses broken experience goals", { review: analysis({ experienceGoals: [{ quality: "speed" }] }) }, []),
  planned("a problem log is a bug fix", { review: analysis({ pullRequest: { ref: "spec/problem-logs/1.md" } }) }, []),
  planned("a prefix is not a bug fix", { review: analysis({ title: "prefix debugging bug_report", body: 3 }) }, []),
  planned("prefers the nearest test of the same program domain", {
    answers: { "domains program": program(source, module("domain-logic", "src", "src/deep/near.test.ts", "src/__tests__/a.ts", "src/notest.ts"), module("shared", "x", "src/zzz.test.ts")) },
    repository: { records: [
      record({ file: "src/z.test.ts", name: "z", domains: { business: [], program: ["domain-logic:src"] }, anchors: [] }),
      record({ file: "test/example.test.ts", name: "b", domains: { business: [], program: ["domain-logic:src"] }, anchors: [] }),
      record({ file: "test/example.test.ts", name: "A", domains: { business: [], program: ["domain-logic:src"] }, anchors: [] }),
      record({ file: "src/a.test.ts", name: "gone", status: "retired", retiredAt: "2026-01-01T00:00:00.000Z", domains: { business: [], program: ["domain-logic:src"] } }),
    ] },
    write: { "repo/src/z.test.ts": "" },
  }),
  planned("covered by an active test", { repository: { records: [record({ anchors: ["b1"], domains: { business: ["feature"], program: ["domain-logic:src"] } })] } }),
  planned("names new tests by the layout", {
    review: analysis({ files: [{ path: "app/$id/a.rs", changed: [changed("r1", "rust", 1)] }, { path: "app/b.CPP", changed: [changed("r2", "cpp", 1)] }, { path: "app/c.cs", changed: [changed("r3", "cs", 1)] }, { path: "Makefile", changed: [changed("r4", "make", 1)] }] }),
    answers: { "domains program": program(module("app", "all", "app/$id/a.rs", "app/b.CPP", "app/c.cs", "Makefile")) },
    repository: { layout: { newTestPath: "tests/{module}/{module}_test.rs" } },
  }),
  planned("names new tests next to the source", {
    review: analysis({ files: [{ path: "app/a.rs", changed: [changed("r1", "rust", 1)] }, { path: "b.cpp", changed: [changed("r2", "cpp", 1)] }, { path: "app/c.cs", changed: [changed("r3", "cs", 1)] }, { path: "app/Makefile", changed: [changed("r4", "make", 1)] }] }),
    answers: { "domains program": program(module("app", "all", "app/a.rs", "b.cpp", "app/c.cs", "app/Makefile")) },
    repository: { runners: { command: {}, vitest: {} } },
  }),
  planned("refuses an unsafe layout", { repository: { layout: { newTestPath: "../{module}.test.ts" } } }, []),

  // --- plan: quota ---
  planned("replaces the oldest probation test", {
    review: analysis({ files: [{ path: "src/example.ts", changed: [changed("b1", "one", 1), changed("b2", "two", 2), changed("b3", "three", 3)] }] }),
    repository: {
      quota: { default: { max: 2 } },
      records: [
        record({ name: "older", status: "probation", createdAt: "2025-01-01T00:00:00.000Z" }),
        record({ name: "newer", status: "probation", createdAt: "2025-01-01T00:00:00.000Z", lastFailedAt: "2025-06-01T00:00:00.000Z" }),
      ],
    },
  }),
  planned("counts numeric and unowned domains", {
    review: analysis({ domain: { targetDomains: [{ name: "10", changedAnchors: ["b1"] }, { name: "9", changedAnchors: ["b1"] }, { name: "a", changedAnchors: ["b1"] }], dualLayer: { unclassifiedAnchors: [] } } }),
    repository: { quota: { domains: { 9: { priority: "low" }, a: { max: 3, priority: "high" } } } },
  }),

  // --- plan: latency guardrails ---
  elegantia("budgets", [200, { items: [
    { id: "AP02", augur: budget(1000, { percentile: 95, scope: "*" }) }, { id: "AP01", augur: budget(1000, { percentile: 95, scope: " " }) },
    { id: "AP03", augur: null }, { id: "AP04" }, { id: "AP-G-1", title: "t", augur: budget(300.5, { scope: "/v1/health" }) }, { id: "AP05", augur: budget(300, { percentile: 99 }) },
  ] }]),
  elegantia("budgets, as text", [200, { items: [{ id: "AP01", augur: budget(1000, { percentile: 95 }) }] }], {}, []),
  elegantia("without budgets, as text", [200, { items: [] }], {}, []),
  elegantia("answering 503", [503, {}], {}, []),
  elegantia("breaking its contract", [200, { items: [{ title: "no id" }, { id: "", augur: { metric: 1, unit: "ms" } }] }]),
  elegantia("already covered", [200, { items: [] }], { repository: { records: [record({ kind: "guardrail", tags: ["latency:api_latency:p95:<=1000ms:*"] })] } }),
  planned("with Elegantia down", { answers: routes, write: { "Elegantia/excubitor.catalog.yaml": catalog(["elegantia", 1]) } }),
  planned("with Elegantia declared twice", { answers: routes, write: { "A/excubitor.catalog.yaml": catalog(["elegantia", 1]), "B/excubitor.catalog.yaml": catalog(["elegantia", 2]), ".hidden/excubitor.catalog.yaml": catalog(["elegantia", 3]) } }, []),
  planned("with Elegantia without a port", { answers: routes, write: { "A/excubitor.catalog.yaml": catalog(["elegantia"]) } }, []),
  planned("with an unreadable catalog root", { answers: routes }, [], { env: { ARS_ROOT: "/nonexistent" } }),
  planned("puts the guardrail on a changed subject without routes", { write: { "repo/excubitor.catalog.yaml": catalog(["worker"], ["web", 4000]) } }),
  planned("cannot place the guardrail", { review: analysis({ files: [] }), answers: { entrypoints: { entries: [route("health", "lib/x.ts", 1)] } } }, []),
  planned("when the entry points break their contract", { answers: { entrypoints: { entries: [{ id: 1, classes: "x", symbol: { line: 1 } }, {}] } } }),
  planned("when the entry points fail", { answers: { entrypoints: undefined } }, []),

  // --- plan: incidents ---
  incident("from a problem log that names the line twice", problem("affected:\n  - src/other.ts:20\n    line: 21"), { answers: found }, []),
  incident("from a problem log", problem("symptoms:\n  - stale value\n  - \"wrong total\"\naffected:\n  - src/example.ts#calculate\n  - file: src/other.ts\n    symbol: 'calculate'\n    line: 21\nroot_cause: stale cache"), { answers: { ...found, callers: { hits: [hit("k1"), hit("k0"), hit("k1")] } } }),
  incident("from an inline list", problem("affected: [src/example.ts::calculate, '']\nsymptoms: ''", "\n"), { answers: found }),
  incident("with a rule in the body", problem("affected: calculate#calculate", "a\r\n---\r\nb\n"), { answers: found }),
  incident("with carriage returns", problem("affected:\n  - src/example.ts#calculate\nsymptoms: slow").replaceAll("\n", "\r\n"), { answers: found }),
  incident("resolved by where", problem("affected: src/other.ts:7"), { answers: { where: { landings: [{ anchor: "w2" }, { deep: { anchorId: "w1", anchor: 3 } }] } } }),
  incident("that Anatomia cannot place", problem("affected: src/other.ts:7"), {}, []),
  incident("outside the program domains", problem("affected: lib/none.ts"), { answers: { where: { anchor: "w1" } } }, []),
  incident("without affected", problem("symptoms: x"), {}, []),
  incident("with broken frontmatter", "\n---\naffected: x\n---\n", {}, []),
  incident("from Vestigium markers", lines({ marker: "calculate", site: "src/example.ts:10" }, { extra: { b: 1 }, site: { zone: "a", file: "src/other.ts", line: 4 }, marker: 12 }, { marker: "again", site: "src/example.ts:10" }), { answers: found }),
  incident("log that is cut inside an emoji", problem("affected: src/other.ts:7", `${"a".repeat(999)}😀 tail`), { answers: { where: { anchor: "w1" } } }),
  incident("from an empty log", "\n", {}, []),
  incident("from a line that is not JSON", `${lines({ marker: "a", site: "b" })}\n{oops`, {}, []),
  incident("from a line without a marker", lines({ site: 3 }), {}, []),
  incident("from a line with a negative line number", lines({ marker: 1, site: { file: "a", line: -1 } }), {}, []),
  tests("incident from a missing file", ["plan", "--incident", "../none"], { setup: (box) => world(box) }),
  failedRun("from a failed run", [
    { testId: testId("test/example.test.ts", "suite works"), status: "failed", durationMs: 1, failureMessage: "expected 2", outputTail: "tail" },
  ]),
  failedRun("from a run whose failures have no anchors", [{ testId: testId("test/command.txt", "command passes"), status: "error", durationMs: 1 }], []),
  failedRun("from a run without failures", [{ testId: "t-1", status: "passed", durationMs: 1 }], []),
  failedRun("from an unknown run", [], [], "r-none"),

  // --- register --from-plan ---
  fromPlan("header, title, neither, missing", [
    target({ key: "a", file: "test/header.test.ts" }), target({ key: "b", file: "test/title.test.ts" }), target({ key: "c", file: "test/example.test.ts" }), target({ key: "d", file: "test/none.test.ts" }),
  ], { write: {
    "repo/test/header.test.ts": `// @augur test:${testId("test/header.test.ts", "Assurance: calculate")}\n// @augur ux: scenario:2, scenario:1,, \n// @augur ux:\n// @augur ux: scenario:1 @augur ux: x\n`,
    "repo/test/title.test.ts": 'it("Assurance: calculate", () => {});\n',
  } }),
  fromPlan("as text", [target({ file: "test/title.test.ts" }), target({ key: "d", file: "test/none.test.ts" })], { write: { "repo/test/title.test.ts": "Assurance: calculate" } }, []),
  fromPlan("nothing", [], {}, []),
  fromPlan("retires what it replaces and tags a budget", [
    target({ key: "guardrail:latency:api_latency:p95:<=1000ms:*", kind: "guardrail", replaces: testId("test/example.test.ts", "suite works"), budget: budget(1000, { percentile: 95 }), elegantiaRefs: ["AP01"], file: "test/title.test.ts" }),
  ], { write: { "repo/test/title.test.ts": "Assurance: calculate" } }),
  fromPlan("of another repository", [], { plan: { repository: "Other/Repo" } }, []),
  tests("register from an unknown plan", ["register", "--from-plan", PLAN], { setup: (box) => world(box) }),
  tests("register from a malformed plan id", ["register", "--from-plan", PLAN.toLowerCase()], { setup: (box) => world(box) }),
  tests("register every kind of mistake", ["register", "--file", "test/example.test.ts", "--name", "x", "--runner", "vitest", "--kind", "smoke", "--program", "p", "--ux", ""], { setup: (box) => box.repository() }),
  tests("register without a file", ["register", "--name", "x"], { setup: (box) => box.repository() }),

  // --- latency: a running service ---
  measured("measures the routes", { "GET /v1/health": okay, "GET /v1/admin": [403, {}] }, ["--json"]),
  measured("measures the routes, as text", { "GET /v1/health": okay, "GET /v1/admin": [401, {}] }),
  measured("over the threshold", { "GET /v1/health": okay, "GET /v1/admin": [404, {}] }, ["--threshold", "1", "--json"], { slow: 20 }),
  measured("of a failing route", { "GET /v1/health": [503, {}], "GET /v1/admin": [500, {}] }, ["--service", "example", "--timeout", "2000"]),
  measured("of a slow route", { "GET /v1/health": okay, "GET /v1/admin": okay }, ["--timeout", "60", "--json"], { slow: 400 }),
  measured("recovers routes from the source", { "GET /v1/a": okay, "GET /b c/é?x=1": okay, "GET /api/status": okay, "GET /shop": okay }, ["--json"], {
    answers: { entrypoints: { entries: [
      route("a", "src/server.ts", 1), route("b", "./src/server.ts", 2, ["registered by hand"]), route("c", "src/server.ts", 3), route("d", "src/server.ts", 3), route("dup", "src/server.ts", 9),
      route("GET", "app/(shop)/shop/route.tsx", 1), route("DELETE", "web/app/x/route.js", 1), route("handler", "src/pages/api/status/index.ts", 1), route("none", "src/none.ts", 4),
      route("main", "src/main.ts", 1, ["GET /main → main()"], ["process"]),
    ] } },
    write: { "repo/src/server.ts": 'app.get("/v1/a", a);\nrouter . all( `/b c/é?x=1` , b );\nmyapp.get("/no", c); api.get("/c/:id",\n c, d);\nserver.post(\'/d\', d)\napp.get("/v1/a", dup)' },
  }),
  tests("latency of a service that is down", ["latency", "--json", "--timeout", "10000"], { setup: (box) => world(box, { answers: routes, write: { "repo/excubitor.catalog.yaml": "# all\nservices :\n  - code: 'example' # the one\n    port: 1\n    health:\n      port: 2\nother:\n  - code: x\n    port: 3\n" } }) }),
  tests("latency without routes", ["latency"], { setup: (box) => world(box, { write: { "repo/excubitor.catalog.yaml": catalog(["example", 1]) } }) }),
  tests("latency with several services", ["latency"], { setup: (box) => world(box, { write: { "repo/excubitor.catalog.yaml": catalog(["a", 1], ["b", 2], ["c"]) } }) }),
  tests("latency of a service without a port", ["latency", "--service", "c"], { setup: (box) => world(box, { write: { "repo/excubitor.catalog.yaml": catalog(["a", 1], ["c"]) } }) }),
  tests("latency of an unknown service", ["latency", "--service", "z"], { setup: (box) => world(box, { write: { "repo/excubitor.catalog.yaml": catalog(["a", 1]) } }) }),
  tests("latency without Anatomia", ["latency"], { setup: (box) => { box.repository(); box.write("repo/excubitor.catalog.yaml", catalog(["a", 1])); } }),

  // --- author: stored plans, old and broken ---
  tests("author reads an old plan", ["author", "--plan", PLAN, "--json"], { setup: (box) => { world(box); box.write(`data/plans/${PLAN}.json`, { createdAt: "2025-01-01T00:00:00.000Z", response: planOf([target()]) }); } }),
  tests("author reads a bare plan", ["author", "--plan", PLAN], { setup: (box) => { world(box); box.write(`data/plans/${PLAN}.json`, planOf([])); } }),
  tests("author refuses a broken plan", ["author", "--plan", PLAN], { setup: (box) => { world(box); box.write(`data/test-plans/${PLAN}.json`, stored(planOf([target({ surprise: 1 })]))); } }),
  tests("author refuses a plan that is not JSON", ["author", "--plan", PLAN], { setup: (box) => { world(box); box.write(`data/test-plans/${PLAN}.json`, "{\"a\":"); } }),
  tests("author with an unknown author", ["author", "--plan", PLAN, "--author", "human"], { setup: (box) => withPlan(box, []) }),
  tests("author with a before that is not a commit", ["author", "--plan", PLAN, "--before", "HEAD~1"], { setup: (box) => withPlan(box, []) }),
  tests("author with a plan of another repository", ["author", "--plan", PLAN], { setup: (box) => withPlan(box, [], { plan: { repository: "Other/Repo" } }) }),

  // --- author --author claude-cli ---
  authored("writes a new file", { file: "test/generated.test.ts", body: BODY }),
  authored("writes a new file, as text", { file: "test/generated.test.ts", body: BODY }, { argv: [] }),
  authored("nests the answer in result", { type: "result", result: JSON.stringify({ file: "./test/generated.test.ts", body: BODY }) }),
  authored("fences the body in result", { result: `\n\`\`\`ts \n\n${BODY}\n\`\`\`\n` }, { targets: [target({ kind: "regression", key: "regression:b1" }, incidentBrief)] }),
  authored("appends to a file with an exemplar", { body: `  ${BODY}\n` }, {
    targets: [target({ file: "test/example.test.ts" }, { exemplars: [{ file: "test/example.test.ts", name: "suite works" }], subject: { symbol: "calculate", file: "src/example.ts", line: 55 } })],
    write: { "repo/test/example.test.ts": "export {};" },
  }),
  authored("reads a plan and an exemplar with half an emoji", { body: BODY }, {
    targets: [target({}, { purpose: "half \ud83d", exemplars: [{ file: "test/example.test.ts", name: "suite works" }] })],
    write: { "repo/test/example.test.ts": `${"b".repeat(7999)}😀` },
  }),
  authored("test that fails stays a candidate", { body: BODY }, { reported: "failed" }),
  authored("answers with something else", "not json"),
  authored("answers without a body", { file: "test/generated.test.ts", other: 1 }),
  authored("answers with a body that is not text", { file: 1, body: ["x"] }),
  authored("answers with a list", []),
  authored("names another file", { file: "test/other.test.ts", body: BODY }),
  authored("names another file in the body", { body: `// file: test/generated.test.ts\n# path : src/x.ts\n${BODY}` }),
  authored("names another file in a diff", { body: `--- /dev/null\n+++ b/test/other.test.ts\n${BODY}` }),
  authored("uses a forbidden word", { body: 'it("uses the Network", () => {});' }),
  authored("is empty", { body: " \n" }),
  authored("is not a test", { body: "function describes() {}" }),
  authored("edits an existing file", { body: `import x from "x";\n${BODY}` }, { targets: [target({ file: "test/example.test.ts" })] }),
  authored("writes for every runner", { body: "#[ test ]\nTEST_F (A, B) {}\n[UnityTest]" }, { targets: ["cargo", "gtest", "unity"].map((runner) => target({ key: runner, runner, file: `test/${runner}.txt` }, { title: runner, subject: { symbol: "s", file: "test/none.ts", line: 0 }, mustNot: ["test"] })) }),
  authored("would write outside the repository", { body: BODY }, { before: (box) => { box.write("outside/x.ts", ""); symlinkSync("../outside", join(box.repo, "linked")); }, targets: [target({ file: "linked/new.test.ts" })] }),
  authored("exits with an error", BODY, { before: (box) => box.write("bin/claude", "#!/bin/sh\ncat >/dev/null\necho broken >&2\nexit 7\n") }),
  authored("is not installed", BODY, {}, { env: { PATH: "/nonexistent" } }),
  authored("checks the commit before the fix", { body: BODY }, { targets: [target({ kind: "regression", key: "regression:b1" }, incidentBrief)], argv: ["--json", "--before", "0000000"] }, { mask: worktree }),
  beforeFix("test fails before the fix", "failed"),
  beforeFix("test already passes before the fix", "passed"),
];
