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
  ...["runtime.ts", "runtime.mjs", "runtime.txt", "../runtime.hpp"].map((path) => at(`runtime sync to ${path}`, ["contracts", "runtime", "sync", "--path", path], good, { files: ["repo"] })),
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
  at("handover contracts lint", ["contracts", "lint", "--json"], typescript, { handover: true }),
  at("handover inject apply", ["inject", "apply", "--project", "."], typescript, { handover: true }),
];
