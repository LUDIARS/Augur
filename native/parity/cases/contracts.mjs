import { rmSync, symlinkSync, utimesSync } from "node:fs";

export const ported = true; // every case below matches in the C++ edition; CI checks it

// contracts lint / report / runtime and inject, for projects whose contracts name C++ files.
// Projects with TypeScript contracts are handed to the Node edition as a whole; the
// `handover` cases check that the hand-over keeps stdout, stderr and the exit code.
const SHAPE = `#include <cmath>
#include "shape.hpp"

namespace geo {
int area(int width, int height) {
  return width * height; // 面積 😀
}

class Box {
 public:
  explicit Box(int side) : side_(side) {}
  int volume() const { return side_ * side_ * side_; }
  auto label(const char* name) const -> const char* { return name; }
 private:
  int side_;
};

int overloaded(int x) { return x; }
int overloaded(double x) { return static_cast<int>(x); }
constexpr int fixed(int x) { return x; }
}  // namespace geo
`;
const PREDICATE = `#pragma once
#include "augur/contract_runtime.hpp"
namespace contracts {
inline const auto area_checks = augur::predicates(
    [](int w, int h) { return w >= 0 && h >= 0; },
    [](int result, int, int) { return result >= 0 ? augur::pass() : augur::fail("negative area"); });
}
`;
const BAD_PREDICATE = "#pragma once\ninline const auto a = 1;\n";
const entry = (id, symbol, extra = {}) => ({ id, criterion: `${symbol} を守る`, symbol, file: "src/shape.cpp", module: "contracts/area.hpp", ...extra });

function project(contracts, { source = SHAPE, manifest = {} } = {}) {
  return (box) => {
    box.write("repo/src/shape.cpp", source);
    box.write("repo/contracts/area.hpp", PREDICATE);
    box.write("repo/contracts/bad.hpp", BAD_PREDICATE);
    box.write("repo/augur.inject.json", { service: "geo", include: ["src/**/*.cpp"], rules: { "contract-wrap": true } });
    box.write("repo/augur.contracts.json", { version: 1, contractsDir: "contracts", importFrom: "augur/contract_runtime.hpp", runtimeFile: "include/augur/contract_runtime.hpp", contracts, ...manifest });
    box.commit();
  };
}
const good = project([entry("C-1", "area"), entry("C-2", "Box.volume")]);
const problems = project([
  entry("C-1", "geo::area"), entry("C-2", "overloaded"), entry("C-3", "fixed"), entry("C-4", "nowhere"),
  entry("C-5", "Box.Box"), entry("C-6", "area", { module: "contracts/bad.hpp" }), entry("C-7", "area", { module: "contracts/none.hpp" }),
  entry("C-8", "area", { file: "src/none.cpp" }),
]);
const event = (contract, msg, ctx = {}, time = "2026-01-05T00:00:00.000Z") => JSON.stringify({ time, msg, ctx: { contract, ...ctx } });
function observed(box) {
  good(box);
  box.write("logs/geo.jsonl", [
    event("C-1", "contract observed"),
    event("C-1", "contract observed", { observed_at: "2026-01-06T09:00:00+09:00" }),
    event("C-1", "contract violated", { phase: "post", reason: "negative area", where: "src/shape.cpp:5" }),
    event("C-2", "contract predicate threw", { reason: "boom" }),
    event("C-9", "contract observed"),
    event("C-1", "contract observed", {}, "09/05/2026"),
    event("C-1", "contract observed", {}, "2025-01-01T00:00:00Z"),
    '{"time":"2026-01-05T00:00:00Z","msg":"other"}',
    "{truncated",
    "",
  ].join("\n"));
}

const at = (name, argv, setup = good, extra = {}) => ({ name, argv, setup, files: ["repo/src", "repo/include"], ...extra });
const report = (name, flags, setup = observed) => at(`report ${name}`, ["contracts", "report", "--logs", "../logs", ...flags], setup);
const typescript = (box) => {
  box.write("repo/src/area.ts", "export function area(w: number, h: number): number {\n  return w * h;\n}\n");
  box.write("repo/contracts/area.contract.ts", "export default { pre: (w: number, h: number) => w >= 0 && h >= 0 };\n");
  box.write("repo/augur.inject.json", { service: "geo", include: ["src/**/*.ts"] });
  box.write("repo/augur.contracts.json", { version: 1, contracts: [entry("C-1", "area", { file: "src/area.ts", module: "contracts/area.contract.ts" })] });
  box.commit();
};

// ---- 書き方ごとの関数と、差し込み済みの状態
const FORMS = `#pragma once
template <class... Ts> int pack(Ts... values) { return 0; }
int variadic(const char* format, ...) { return 0; }
int unnamed(int, int b) { return b; }
auto deduced(int x) { return x; }
int none(void) { return 1; }
const std::string& reference(const std::string& text, int* out = nullptr) { return text; }
static inline const int* pointer(int (&values)[3], int (*callback)(int)) { return values; }
Task<int> task(int x) { co_return x; }
int declared(int x);
struct Outer { struct Inner { int depth(int a) { return a; } }; ~Outer() {} };
int Outer::Late::run(int a) { return a; }
namespace a::b { namespace { int hidden(int a) { return a; } } }
int broken(int x) { return x;
`;
const forms = project(["pack", "variadic", "unnamed", "deduced", "none", "reference", "pointer", "task", "declared", "Outer.Inner.depth", "Inner.depth", "Outer.~Outer", "Late.run", "Outer::Late::run", "a::b::hidden", "hidden", "b.hidden", ".x", "x.", "broken"]
  .map((symbol, index) => entry(`C-${index}`, symbol)), { source: FORMS });
const contractsFile = (value) => (box) => { good(box); box.write("repo/augur.contracts.json", value); };
const injectFile = (value, contracts = [entry("C-1", "area")]) => (box) => { project(contracts)(box); box.write("repo/augur.inject.json", value); };
const inject = (action, ...flags) => ["inject", action, "--project", ".", ...flags];
/** Events for the markers `inject apply` has just written. */
const logged = (lines) => (box) => {
  const ids = Object.fromEntries([...box.read("repo/src/shape.cpp").matchAll(/ContractSpec\{"([^"]+)", "([0-9a-f]{8})"/g)].map((hit) => [hit[1], hit[2]]));
  box.write("logs/a.jsonl", lines(ids).map((line) => (typeof line === "string" ? line : JSON.stringify(line))).join("\n"));
};
const wrapped = (lines, ...reports) => ({
  setup: project([entry("C-1", "area"), entry("C-2", "Box.volume", { criterion: "体積 | 😀\n2行目" }), entry("C-3", "Box.label")]),
  steps: [
    { argv: inject("apply", "--rule", "contract-wrap") },
    ...reports.map((flags) => ({ argv: (box) => { logged(lines)(box); return ["contracts", "report", "--logs", "../logs", ...flags]; } })),
  ],
});
const said = (id, msg, contract, ctx = {}, time = "2026-01-05T00:00:00Z") => ({ time, msg, ctx: { contract, id, ...ctx } });
const verdicts = (ids) => [
  said(ids["C-1"], "contract observed", "C-1"),
  said(ids["C-1"], "contract observed", "C-1", {}, "2026-01-07T09:30:00.123456+09:00"),
  said(ids["C-2"], "contract violated", "C-2", { phase: "pre", reason: "a|b\nc", where: "src/shape.cpp:12" }),
  said(ids["C-2"], "contract violated", "C-2", { phase: "ok" }, "2026-01-06T00:00:00Z"),
  said(ids["C-2"], "contract violated", "C-2", { phase: "postThrow", reason: "same time, later line" }, "2026-01-06T00:00:00Z"),
  said(ids["C-2"], "contract violated", "C-2", { phase: "zzz", reason: "oldest" }, "2026-01-01T00:00:00Z"),
  said(ids["C-2"], "contract predicate threw", "C-2", { reason: 3 }, "2026-01-02T00:00:00Z"),
  said(ids["C-2"], "contract violated", "C-2", { phase: "invariant", reason: "undated" }, null),
  said("00000000", "contract violated", "C-1"),
  said(ids["C-3"], "toString", "C-1"),
];
const oddTimes = (ids) => [
  ...[0, 1.9, -1, 1767225600000, 1767225600000000, -62167219200001, 253402300800000, 8.64e15, 8.64e15 + 1, "2026-01-05T00:00:00", "2026-01-05 00:00:00Z", "2026-02-30T00:00:00Z", "2026-13-01T00:00:00Z", "2026-01-05T24:00:00Z", "2026-01-05T10:00:60Z",
    "2026-01-05T00:00:00.Z", "2026-01-05T00:00:00+24:00", "0000-01-01T00:00:00+01:00", "9999-12-31T23:59:59-01:00", "", true]
    .map((observed_at, index) => said(ids["C-1"], "contract violated", "C-1", { reason: `r${index}`, observed_at }, null)),
  { ts: "2026-01-05T00:00:00Z", msg: "contract observed", ctx: { contract: "C-1", id: ids["C-1"] } },
  said(ids["C-1"], "constructor", "C-1"), said(ids["C-1"], "__proto__", "C-1"),
  "\ufeff" + JSON.stringify(said(ids["C-1"], "contract observed", "C-1")) + "\r",
  "[]", "null", "3", '{"msg":"contract observed","ctx":[]}', '{"msg":"contract observed"}', "   \t",
];
const added = (name, path = "src/shape.cpp") => ({
  temporary: true,
  diff: { available: true, files: [{ path, status: "modified", added: [{ anchor: "a", name, line: 1 }], changed: [], removed: [] }], anchors: { added: [], changed: [], all: [] } },
  domain: { targetDomains: [], dualLayer: { unclassifiedAnchors: [] } }, quality: { changedFunctions: [] }, architecture: { changedViolations: [] },
});
const marked = (text) => project([entry("C-1", "area")], { source: `${SHAPE}${text}` });

export default [
  at("lint clean", ["contracts", "lint"]),
  at("lint problems json", ["contracts", "lint", "--json"], problems),
  at("lint problems text", ["contracts", "lint"], problems),
  at("lint without a manifest", ["contracts", "lint"], (box) => box.repository()),
  at("lint duplicate ids", ["contracts", "lint"], project([entry("C-1", "area"), entry("C-1", "area")])),
  at("lint an unknown field", ["contracts", "lint"], project([{ ...entry("C-1", "area"), extra: true }])),
  report("all json", ["--all", "--json"]),
  report("all text", ["--all"]),
  report("all markdown", ["--all", "--markdown"]),
  report("since", ["--since", "2026-01-05T12:00:00Z", "--json"]),
  report("acceptance", ["--since", "2026-01-01T00:00:00Z", "--acceptance", "--json"]),
  report("without a window", []),
  report("with a bad window", ["--since", "yesterday"]),
  report("acceptance over everything", ["--all", "--acceptance"]),
  report("acceptance over sampled contracts", ["--since", "2026-01-01T00:00:00Z", "--acceptance"], project([entry("C-1", "area", { sample: 0.5 })])),
  report("without logs", ["--all"], good),
  at("runtime sync", ["contracts", "runtime", "sync"]),
  at("runtime check missing", ["contracts", "runtime", "check", "--json"]),
  { name: "runtime sync, check, edit, check", setup: good, files: ["repo/include"], steps: [
    { argv: ["contracts", "runtime", "sync", "--json"] },
    { argv: ["contracts", "runtime", "check"] },
    { argv: (box) => { box.write("repo/include/augur/contract_runtime.hpp", `${box.read("repo/include/augur/contract_runtime.hpp")}// edited\n`); return ["contracts", "runtime", "check", "--json"]; } },
    { argv: ["contracts", "runtime", "sync"] },
  ] },
  // Only the copy itself: the Node edition also logs its own contracts to <cwd>/logs/contracts.jsonl.
  ...["runtime.ts", "runtime.mjs", "runtime.txt", "../runtime.hpp"].map((path) => at(`runtime sync to ${path}`, ["contracts", "runtime", "sync", "--path", path], good, { files: [`repo/${path}`, "repo/include"] })),
  at("inject scan json", ["inject", "scan", "--project", ".", "--json"]),
  at("inject scan problems", ["inject", "scan", "--project", "."], problems),
  at("inject check strict", ["inject", "check", "--project", ".", "--strict"]),
  at("inject apply dry run", ["inject", "apply", "--project", ".", "--dry-run", "--json"]),
  at("inject apply", ["inject", "apply", "--project", ".", "--rule", "contract-wrap"]),
  at("inject apply CRLF", ["inject", "apply", "--project", "."], project([entry("C-1", "area")], { source: SHAPE.replaceAll("\n", "\r\n") })),
  { name: "inject apply, apply again, check, remove", setup: good, files: ["repo/src"], steps: [
    { argv: ["inject", "apply", "--project", ".", "--json"] },
    { argv: ["inject", "apply", "--project", ".", "--json"] },
    { argv: ["inject", "check", "--project", ".", "--strict", "--json"] },
    { argv: ["inject", "remove", "--project", ".", "--json"] },
  ] },
  at("inject without a project", ["inject", "scan"]),
  at("inject unknown action", ["inject", "zzz"]),
  at("inject unknown rule", ["inject", "scan", "--project", ".", "--rule", "zzz"]),
  at("lint every form", ["contracts", "lint", "--json"], forms),
  at("inject apply every form", inject("apply"), forms),
  at("lint a TypeScript runtime import", ["contracts", "lint"], project([entry("C-1", "area"), entry("C-1000000", "none")], { manifest: { importFrom: "@ludiars/log-weaver" } })),
  at("inject a TypeScript runtime import", inject("check", "--strict"), project([entry("C-1", "area")], { manifest: { importFrom: "@ludiars/log-weaver" } })),
  at("lint another project", ["contracts", "lint", "--project", "../repo/./", "--json"], problems, { cwd: "logs" }),
  at("lint a missing project", ["contracts", "lint", "--project", "../none/deeper"]),
  at("lint a manifest that is not JSON", ["contracts", "lint"], contractsFile("{\n  nope")),
  at("lint an unknown option", ["contracts", "lint", "--zzz", "1"]),
  at("contracts unknown verb", ["contracts", "zzz"]),
  at("contracts runtime unknown verb", ["contracts", "runtime", "zzz"]),
  at("lint a link that leaves the project", ["contracts", "lint"], (box) => {
    good(box);
    box.write("outside.hpp", PREDICATE);
    symlinkSync("../../outside.hpp", `${box.repo}/contracts/link.hpp`);
    box.write("repo/augur.contracts.json", { version: 1, importFrom: "augur/contract_runtime.hpp", contracts: [entry("C-1", "area", { module: "contracts/link.hpp" })] });
  }),
  { name: "report verdicts", ...wrapped(verdicts, ["--all", "--json"], ["--all"], ["--all", "--markdown"], ["--since", "2026-01-02T00:00:00Z", "--json"], ["--since", "2026-01-06T00:00:00+00:00", "--acceptance"], ["--since", "2026-01-05T00:00:00.001Z", "--markdown"]) },
  { name: "report half of a surrogate pair", ...wrapped((ids) => [said(ids["C-1"], "contract violated", "C-1", { reason: "x\ud83d", where: "\ude00" })], ["--all", "--json"], ["--all"], ["--all", "--markdown"], ["--since", "2026-01-01T00:00:00Z", "--acceptance"]) },
  { name: "report odd times and lines", ...wrapped(oddTimes, ["--all", "--json"], ["--since", "2026-01-05T00:00:00Z"]) },
  at("report of a log last written before the window", ["contracts", "report", "--logs", "../logs", "--since", "2026-01-02T00:00:00Z", "--json"], (box) => { observed(box); utimesSync(box.write("logs/old.jsonl", event("C-1", "contract violated")), 0, 0); }),
  ...Object.entries({ text: ["--all"], json: ["--all", "--json"], markdown: ["--all", "--markdown"], acceptance: ["--since", "2026-01-05T00:00:00Z", "--acceptance"] })
    .map(([label, flags]) => at(`report without a log directory, ${label}`, ["contracts", "report", "--logs", "../nowhere", ...flags], good)),
  report("json and markdown", ["--all", "--json", "--markdown"]),
  report("acceptance and markdown", ["--since", "2026-01-05T00:00:00Z", "--acceptance", "--markdown"]),
  report("since and all", ["--since", "2026-01-05T00:00:00Z", "--all"]),
  at("report logs from the environment", ["contracts", "report", "--all", "--json"], observed, { env: { VESTIGIUM_LOGS_DIR: "../logs" } }),
  at("report logs of the project", ["contracts", "report", "--all", "--json"], (box) => { good(box); box.write("repo/logs/x.jsonl/y", ""); box.write("repo/logs/b.jsonl", event("C-1", "contract observed")); }),
  at("report without an inject manifest", ["contracts", "report", "--all", "--logs", "../logs"], (box) => { observed(box); rmSync(`${box.repo}/augur.inject.json`); }),
  at("runtime without a path", ["contracts", "runtime", "check"], contractsFile({ version: 1, contracts: [] })),
  at("runtime of a project without a manifest", ["contracts", "runtime", "check"], (box) => box.repository()),
  ...Object.entries({
    unmanaged: () => "#pragma once\n",
    "older template": (text) => text.replace("version=3", "version=2"),
    "huge version": (text) => text.replace("version=3", "version=123456789012345678901234567890"),
    CRLF: (text) => text.replaceAll("\n", "\r\n"),
    "no notice": (text) => text.replace(/\n.*\n/, "\n"),
  }).map(([label, edit]) => ({ name: `runtime check ${label}`, setup: good, files: ["repo/include"], steps: [
    { argv: ["contracts", "runtime", "sync"] },
    { argv: (box) => { box.write("repo/include/augur/contract_runtime.hpp", edit(box.read("repo/include/augur/contract_runtime.hpp"))); return ["contracts", "runtime", "check", "--json"]; } },
    { argv: ["contracts", "runtime", "check"] },
    { argv: ["contracts", "runtime", "sync"] },
  ] })),
  at("runtime sync through a link that leaves the project", ["contracts", "runtime", "sync", "--path", "out/a/runtime.hpp"], (box) => { good(box); symlinkSync("../logs", `${box.repo}/out`); }, { files: ["logs/a"] }),

  at("inject two contracts on one function, sampled", inject("apply"), project([entry("C-1", "area", { sample: 0.25 }), entry('C-"2\\', "geo::area", { sample: 1e-7 })])),
  at("inject after the last include", inject("apply"), project([entry("C-1", "f")], { source: "#pragma  once\r\n  #  include <a> // x\r\nint f(int a) { return a; }\r\n#include \"b\"" })),
  at("inject without includes", inject("apply"), project([entry("C-1", "f")], { source: "int f(int a) { return a; }" })),
  at("inject beside an existing include", inject("apply"), project([entry("C-1", "f")], { source: '#include <augur/contract_runtime.hpp>\n# include "../contracts/area.hpp"\n#include_next <z>\nint f(int a) { return a; }\n' })),
  at("inject check orphans", inject("check", "--json"), marked("/* augur-inject:contract-wrap:00000000 */\n/* augur-inject:silent-catch:0123abcd */\n/* augur-inject:zz:123 */\n")),
  at("inject check lonely imports", inject("check"), marked("#include \"x\" /* augur-inject:import:00000000 */\n/* augur-inject:contract-end:0123abcd */\n")),
  at("inject remove odd shapes", inject("remove"), marked('#include "x" /* augur-inject:import:00000000 */\r\n #include "y" /* augur-inject:import:00000001 */\nx }, a, 1); /* augur-inject:contract-end:00000002 */\n}, a, b_2); /* augur-inject:contract-end:00000003 */ return ::augur::invoke_observed(\n/* augur-inject:contract-wrap:00000004 */ /* augur-inject:silent-catch:00000005 */')),
  at("inject remove another rule", inject("remove", "--rule", "silent-catch"), marked("/* augur-inject:contract-wrap:00000000 */\n")),
  at("inject check another rule", inject("check", "--rule", "silent-catch", "--rule", "entry-runtime", "--json")),
  at("inject with the rule off", inject("apply"), injectFile({ service: "geo", include: ["src/**/*.cpp"], rules: { "contract-wrap": false } })),
  at("inject a file no glob covers", inject("check"), injectFile({ service: "geo", include: ["none/*"] }, [entry("C-1", "area"), entry("C-2", "area", { file: "src/none.cpp" })])),
  ...["src/shap?e.cpp", "**/shape.*", "src/*?.cpp", "**?/shape.cpp", "sr[c]/**", "src/**??pp"].map((glob) => at(`inject include ${glob}`, inject("check", "--json"), injectFile({ service: "geo", include: [glob], exclude: ["**/none*"] }, []))),
  at("inject a glob that is no pattern", inject("check"), injectFile({ service: "geo", include: ["*??.cpp"] })),
  at("inject without an inject manifest", inject("check", "--json"), (box) => { good(box); rmSync(`${box.repo}/augur.inject.json`); }),
  at("inject a missing project", ["inject", "check", "--project", "../none"]),
  at("inject an invalid inject manifest", inject("check"), injectFile({ service: 1, include: [""], rules: { zzz: true, "contract-wrap": "x" }, importFrom: "", extra: 1, b: 2, runtime: [] })),
  at("inject an invalid contracts manifest", inject("check"), contractsFile({ version: 2, contractsDir: "..", contracts: [{ ...entry("C-1", "area"), file: "", mode: "x", sample: 3 }, { mode: 3, sample: -1 }, 5] })),
  at("inject duplicate contracts", inject("check"), contractsFile({ version: 1, contracts: [entry("C-1", "area"), entry("C-1", "area")] })),
  at("inject a contracts manifest without a version", inject("check"), contractsFile({ contracts: [] })),

  ...Object.entries({
    "the added function": added("area"), "an added method": added("volume"), "another file": added("area", "src/other.cpp"),
    "an invalid analysis": { temporary: false, diff: { files: [{ path: 1, status: "z", added: [{ line: 1.5 }] }, { added: [{ line: -1, name: "x" }] }] } },
  }).map(([label, analysis]) => at(`inject apply --analysis with ${label}`, inject("apply", "--analysis", "../analysis.json"), (box) => { good(box); box.write("analysis.json", analysis); })),
  at("inject apply --analysis --include-existing", inject("apply", "--analysis", "../none.json", "--include-existing", "--json")),
  at("inject apply with a missing analysis", inject("apply", "--analysis", "../none.json")),
  at("inject apply --diff-base", inject("apply", "--diff-base", "main"), (box) => { good(box); box.anatomia({ "pr-review": added("area") }); }, { files: ["repo/src", "Anatomia/calls.jsonl"] }),
  at("inject apply --diff-base without an answer", inject("apply", "--diff-base", "main"), (box) => { good(box); box.anatomia({}); }),
  at("inject --diff-base and --analysis", inject("scan", "--diff-base", "a", "--analysis", "b")),
  at("inject --project and --fleet", inject("scan", "--fleet", "a")),
  at("inject unknown option", inject("scan", "--zzz")),
  ...Object.entries({
    "two projects": { projects: ["repo", "./repo"] }, "one failure": { projects: ["repo", "none"] },
    "no projects": { projects: [] }, "an unknown field": { projects: ["repo"], x: 1 }, "no JSON": "nope",
  }).flatMap(([label, fleet]) => [[], ["--json"]].map((flags) => at(`inject fleet with ${label}${flags.length > 0 ? " json" : ""}`, ["inject", "check", "--fleet", "../fleet.json", "--strict", ...flags], (box) => { good(box); box.write("fleet.json", fleet); }))),
  at("handover contracts lint", ["contracts", "lint", "--json"], typescript, { handover: true }),
  at("handover contracts report", ["contracts", "report", "--all", "--json", "--logs", "../logs"], typescript, { handover: true }),
  at("handover inject for a TypeScript file beside C++ contracts", inject("check", "--json"), (box) => { box.write("repo/src/a.ts", "try { x(); } catch {}\n"); injectFile({ service: "geo", include: ["src/**"] })(box); }, { handover: true }),
  at("handover inject apply", ["inject", "apply", "--project", "."], typescript, { handover: true }),
];
