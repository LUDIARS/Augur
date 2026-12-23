// tests plan / author / register / latency: the commands that talk to Anatomia, Claude and
// running services, and what they put into the registry.
import { readFileSync } from "node:fs";
import { join } from "node:path";
import { augurRoot } from "../lib/sandbox.mjs";

const fixture = (name) => JSON.parse(readFileSync(join(augurRoot, "test", "tests", "fixtures", "anatomia", name), "utf8"));
/** The recorded pr-review, reduced to its first functions: Augur starts Anatomia once per anchor. */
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
];
