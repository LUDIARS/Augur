// The Node edition and the C++ edition run bundles of one repository into one data directory at
// the same time, as Revisor does per domain while the switch is under way. Every run must be
// stored, and the ledger must count every one of them.
//
//   node native/tests/ledger/mixed_editions.mjs <augur executable>
import { spawn } from "node:child_process";
import { existsSync, readFileSync, rmSync } from "node:fs";
import { join, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";
import { augurRoot, record, Sandbox } from "../../parity/lib/sandbox.mjs";

const SKIPPED = 77; // SKIP_RETURN_CODE in src/ledger/CMakeLists.txt
if (!existsSync(join(augurRoot, "node_modules", "zod"))) {
  console.log("skipped: the Node edition's packages are not installed (npm ci)");
  process.exit(SKIPPED);
}

const PER_EDITION = 6;
const native = [resolve(process.argv[2])];
const node = [process.execPath, join(augurRoot, "bin", "augur-node.mjs")];
const box = new Sandbox();
try {
  const command = (name) => record({ name, file: "test/command.txt", runner: "command", command: ["true"], domains: { business: [name], program: ["p"] }, passStreak: 0, runs: 0 });
  const domains = ["first", "second"];
  box.repository({ records: domains.map(command) });

  const jobs = [native, node].flatMap((edition) => Array.from({ length: PER_EDITION }, (_, index) => [edition, domains[index % 2]]));
  const results = await Promise.all(jobs.map(([edition, domain]) => run(edition, domain)));
  const failed = results.filter((result) => result.code !== 0);
  check(failed.length === 0, `every run succeeds: ${JSON.stringify(failed)}`);

  const ids = results.map((result) => JSON.parse(result.stdout).runId).sort();
  const database = new DatabaseSync(join(box.data, "runs.sqlite"), { readOnly: true });
  const stored = database.prepare("SELECT run_id FROM runs ORDER BY run_id").all().map((row) => row.run_id);
  const integrity = database.prepare("PRAGMA integrity_check").get().integrity_check;
  database.close();
  check(integrity === "ok", `the database is sound: ${integrity}`);
  check(JSON.stringify(stored) === JSON.stringify(ids), `every run is stored: ${stored.length} of ${ids.length}`);

  const ledger = readFileSync(join(box.repo, ".augur", "tests.jsonl"), "utf8").trim().split("\n").map((line) => JSON.parse(line));
  check(ledger.length === 2 && ledger.every((test) => test.runs === PER_EDITION && test.passStreak === PER_EDITION), `the ledger counts every run: ${JSON.stringify(ledger.map((test) => test.runs))}`);
  check(!existsSync(join(box.repo, ".augur", "tests.jsonl.lock")), "no lock is left behind");
  console.log(`ok: ${ids.length} runs, ${PER_EDITION} per edition`);
} finally {
  rmSync(box.root, { recursive: true, force: true });
}

function run([program, ...before], domain) {
  return new Promise((done, reject) => {
    const child = spawn(program, [...before, "tests", "run", "--bundle", `domain:${domain}`, "--json"], { cwd: box.repo, env: { ...box.env, AUGUR_NO_HANDOVER: "1" }, stdio: ["ignore", "pipe", "pipe"] });
    let stdout = "", stderr = "";
    child.stdout.on("data", (chunk) => (stdout += chunk));
    child.stderr.on("data", (chunk) => (stderr += chunk));
    child.on("error", reject);
    child.on("close", (code) => done({ program, code, stdout, stderr }));
  });
}

function check(condition, message) {
  if (!condition) throw new Error(message);
}
