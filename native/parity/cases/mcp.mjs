// The stdio MCP server: one JSON-RPC document per line. Answers carry the request's id and may
// come back in another order, so their lines are compared sorted (`unordered`).
import { join } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { record, testId } from "../lib/sandbox.mjs";
import { closeService, portMask, service } from "../lib/service.mjs";

export const ported = true; // every case below matches in the C++ edition; CI checks it

const request = (id, method, params) => ({ jsonrpc: "2.0", id, method, ...(params === undefined ? {} : { params }) });
const HELLO = { protocolVersion: "2025-06-18", capabilities: {}, clientInfo: { name: "parity", version: "1" } };
const session = (...messages) => [request(0, "initialize", HELLO), { jsonrpc: "2.0", method: "notifications/initialized" }, ...messages]
  .map((message) => `${typeof message === "string" ? message : JSON.stringify(message)}\n`).join("");
const files = ["repo/.augur/tests.jsonl", "repo/test/generated.test.ts", "data"];
const mcp = (name, messages, extra = {}) => ({ name, argv: ["mcp"], stdin: session(...messages), setup: (box) => box.repository(), files, unordered: true, ...extra });
/** One tools/call; `args` is left out when undefined. */
const call = (name, tool, args, extra) => mcp(name, [request(1, "tools/call", { name: `augur_tests_${tool}`, ...(args === undefined ? {} : { arguments: args }) })], extra);
const run = (name, args, extra) => call(`run ${name}`, "run", { repoPath: ".", ...args }, extra);
const read = (name, uri, extra) => mcp(`read ${name}`, [request(1, "resources/read", { uri })], extra);

const PASSING = testId("test/example.test.ts", "suite works");
const RUN = "r-20260101000000000-0a1b2c3d";
const at = "2026-01-05T00:00:00.000Z";
/** The usual repository, known to Augur by name, with one stored run. */
function stored(box, overrides = {}) {
  box.repository();
  box.write("data/repositories.json", { "Example/Repo": box.repo, "日本/語": box.repo });
  const saved = {
    runId: RUN, repository: "Example/Repo", repoPath: box.repo, headSha: "a".repeat(40), branch: null,
    bundle: { kind: "all", selector: null, testIds: [PASSING], reason: { [PASSING]: "all" } }, bus: "local", startedAt: at, finishedAt: at, durationMs: 1,
    results: [{ testId: PASSING, status: "passed", durationMs: 1 }], summary: { total: 1, passed: 1, failed: 0, skipped: 0, error: 0 }, status: "passed", ...overrides,
  };
  const database = new DatabaseSync(join(box.data, "runs.sqlite"));
  database.exec("CREATE TABLE runs (run_id TEXT PRIMARY KEY, repository TEXT NOT NULL, started_at TEXT NOT NULL, data TEXT NOT NULL)");
  database.prepare("INSERT INTO runs VALUES (?, ?, ?, ?)").run(saved.runId, saved.repository, saved.startedAt, JSON.stringify(saved));
  database.close();
}
const withRun = (overrides) => ({ setup: (box) => stored(box, overrides) });

const PLAN = "plan_0123456789ABCDEFGHJKMNPQRS";
/** A stored plan with one target, and the test file a session wrote for it. */
const withPlan = { setup: (box) => {
  box.repository();
  box.write("repo/src/example.ts", "export const calculate = (x: number) => x;\n");
  box.write("repo/test/generated.test.ts", "// @augur ux: UX-2, UX-1\nit('Assurance: calculate', () => {});\n");
  const target = {
    key: "assurance:b1", kind: "assurance", priority: "medium", domains: { business: ["feature"], program: ["domain-logic:src"] },
    anchors: ["b1"], impacted: [], file: "test/generated.test.ts", runner: "vitest", runtime: false,
    brief: { title: "Assurance: calculate", purpose: "Prove calculate.", subject: { symbol: "calculate", file: "src/example.ts", line: 1 }, risks: ["contract"], exemplars: [], mustAssert: ["return value"], mustNot: ["network", "real database", "sleep"] },
  };
  const plan = { planId: PLAN, repository: "Example/Repo", headSha: "a".repeat(40), source: { type: "pr", ref: "1" }, status: "ready", blockers: [], targets: [target], dropped: [], quota: {} };
  box.write(`data/test-plans/${PLAN}.json`, { kind: "test-plan", planId: PLAN, createdAt: "2026-01-01T00:00:00.000Z", repoPath: ".", plan });
} };

const accepted = { verdict: { decision: "accept", by: "neco", at } };
const flagged = (name, reply, overrides = accepted, pullRequestId = "12") => call(`flag ${name}`, "flag", { runId: RUN, pullRequestId }, {
  setup: async (box) => { stored(box, overrides); box.env.AUGUR_REVISOR_URL = await service(box, { "POST /api/local-prs/12/verification": reply }); },
  files: [...files, "requests.json"], teardown: closeService, mask: portMask,
});
const hello = (name, params) => mcp(`initialize ${name}`, [request(1, "initialize", params)]);

export default [
  mcp("handshake", []),
  hello("with an older version", { ...HELLO, protocolVersion: "2024-11-05" }),
  hello("with an unknown version", { ...HELLO, protocolVersion: "1999-01-01" }),
  hello("without the fields", {}),
  hello("without params", undefined),
  hello("with a nameless client", { ...HELLO, clientInfo: { version: 1 } }),
  mcp("ping", [request(1, "ping"), request("two", "ping", { _meta: { progressToken: 1 } })]),
  mcp("tools and resources", [request(1, "tools/list"), request(2, "resources/templates/list"), request(3, "resources/list", { cursor: "x" })]),
  mcp("a cursor of the wrong type", [request(1, "tools/list", { cursor: 3 })]),
  mcp("unknown methods", ["nope/nope", "prompts/list", "logging/setLevel", "completion/complete"].map((method, index) => request(index + 1, method, {}))),
  mcp("lines that are not requests", ["", "{oops", "[]", "3", { ...request(1, "ping"), jsonrpc: "1.0" }, request(1.5, "ping"), request(null, "ping"), request(1, "ping", []), { ...request(1, "ping"), extra: 1 }, request(1, 3), { jsonrpc: "2.0", id: 1, result: {} }, "{\"jsonrpc\":\"2.0\",\"id\":9,\"method\":\"ping\"}\r"]),
  mcp("unknown tool", [request(1, "tools/call", { name: "augur_nope", arguments: {} })]),
  mcp("calls without a name", [request(1, "tools/call"), request(2, "tools/call", {}), request(3, "tools/call", { name: 3 }), request(4, "tools/call", { name: "augur_tests_list", arguments: 3 })]),
  mcp("a call as a task", [request(1, "tools/call", { name: "augur_tests_list", arguments: {}, task: {} })]),

  call("list", "list", { repoPath: "." }),
  call("list by domain, kind and status", "list", { repoPath: ".", domain: "feature", kind: "assurance", status: "active", unknown: 1 }),
  call("list by name", "list", { repository: "Example/Repo" }, withRun()),
  call("list without arguments", "list"),
  call("list without a repository", "list", {}),
  call("list with a wrong type", "list", { repoPath: 3 }),
  call("list with a wrong kind", "list", { repoPath: ".", kind: "zzz" }),
  call("list of a missing folder", "list", { repoPath: "nope" }),
  call("list of a broken ledger", "list", { repoPath: "." }, { setup: (box) => { box.repository(); box.write("repo/.augur/tests.jsonl", `${JSON.stringify({ ...record(), extra: 1 })}\nnope\n`); } }),
  call("unconfigured repository", "list", { repository: "No/Such" }),
  call("catalog", "catalog", { repoPath: "." }, withRun()),

  run("by ids", { bundle: `ids:${PASSING}` }),
  run("everything", { bundle: "all" }),
  run("by domain", { bundle: { kind: "domain", selector: "feature" } }),
  run("with a loose id list", { bundle: { kind: "ids", selector: `a, ,${PASSING}` } }),
  run("with a selector that all ignores", { bundle: { kind: "all", selector: "x" } }),
  run("of a domain without a selector", { bundle: { kind: "domain", selector: null } }),
  run("of nothing", { bundle: { kind: "domain", selector: "nope" } }),
  run("without a bundle", {}),
  run("with a wrong bundle", { bundle: { kind: "zz" } }),
  run("with an unreadable bundle", { bundle: "zz" }),
  run("on an unknown bus", { bundle: "all", bus: "zz" }),
  run("at another head", { bundle: "all", head: "abc", cached: true }),
  run("with a wrong flag", { bundle: "all", cached: "yes" }),
  run("of a pull request without Anatomia", { bundle: { kind: "pr" } }),
  call("run without a repository", "run", { bundle: "all" }),
  call("runs", "runs", {}),
  call("runs that match", "runs", { repository: "Example/Repo", headSha: "a".repeat(40), since: "2026-01-01T00:00:00.000Z", status: "passed", bundleKind: "all" }, withRun()),
  call("runs of another kind", "runs", { bundleKind: "pr" }, withRun()),
  call("runs with a wrong status", "runs", { status: "zz" }),
  call("runs with a wrong time", "runs", { since: "yesterday" }),

  call("report", "report", { runId: RUN }, withRun()),
  call("report as JSON", "report", { runId: RUN, format: "json" }, withRun(accepted)),
  call("report of a missing run", "report", { runId: "r-x" }),
  call("report in a wrong format", "report", { runId: RUN, format: "xml" }),
  ...["markdown", "json"].map((format) => call(`handover of a ${format} report when the contracts are TypeScript`, "report", { runId: RUN, format }, { handover: true, setup: (box) => {
    stored(box);
    box.write("repo/augur.inject.json", { service: "geo", include: ["src/**/*.ts"] });
    box.write("repo/src/area.ts", "export function area(size: number): number {\n  return size * size;\n}\n");
    box.write("repo/contracts/area.contract.ts", "export default { pre: (size: number) => size >= 0 };\n");
    box.write("repo/augur.contracts.json", { version: 1, contracts: [{ id: "C-1", criterion: "C-1 area: 負の大きさは無い", symbol: "area", file: "src/area.ts", module: "contracts/area.contract.ts" }] });
  } })),
  call("verdict", "verdict", { runId: RUN, decision: "reject", by: "neco", note: "半端 😀" }, withRun()),
  call("verdict of the wrong shape", "verdict", { runId: RUN, decision: "maybe", by: 1 }, withRun()),
  call("verdict of a missing run", "verdict", { runId: "r-x", decision: "accept", by: "neco" }),
  flagged("sent", [200, {}]),
  flagged("rejected", [409, { error: "closed" }]),
  flagged("without a verdict", [200, {}], {}),

  call("plan without a source", "plan", { repoPath: "." }),
  call("plan from an unknown source", "plan", { repoPath: ".", source: { type: "zz" } }),
  call("plan without a repository", "plan", { source: { type: "pr" } }),
  call("author", "author", { repoPath: ".", planId: PLAN, author: "session" }, withPlan),
  call("author with Claude", "author", { repoPath: ".", planId: PLAN, author: "claude-cli" }, { setup: (box) => { withPlan.setup(box); box.claude({ body: "describe('calculate', () => { it('Assurance: calculate', () => {}); });" }); } }),
  call("author with a wrong commit", "author", { repoPath: ".", planId: PLAN, author: "session", before: "zz" }, withPlan),
  call("author of a wrong plan", "author", { repoPath: ".", planId: "x", author: "session" }),
  call("author without arguments", "author", { planId: PLAN }),
  call("register from a plan", "register_from_plan", { repoPath: ".", planId: PLAN }, withPlan),
  call("register from a missing plan", "register_from_plan", { repoPath: ".", planId: PLAN }),

  read("the catalog", "augur://tests/Example%2FRepo/catalog", withRun()),
  read("the catalog of a Japanese name", "augur://tests/日本%2f語/catalog", withRun()),
  read("an unknown repository", "augur://tests/a b/catalog"),
  read("a path with dots", "augur://tests/a/../b/catalog"),
  ...["augur://tests/a/b/catalog", "augur://tests/a,b/catalog", "augur://TESTS/a/catalog", "augur://tests/a/catalog?x=1", "augur://tests", "http://Example.com/x", "nope", "augur://tests/%zz/catalog"].map((uri) => read(uri, uri)),
  mcp("read without a uri", [request(1, "resources/read", {})]),
];
