// What legitimately differs between two runs of the same edition: where the sandbox is, the
// clock, random ids and measured durations. Nothing else is masked; add to the documented
// differences in README.md before adding a rule here.
import { existsSync, readFileSync, readdirSync, statSync } from "node:fs";
import { join, relative, resolve } from "node:path";
import { DatabaseSync } from "node:sqlite";

export function normalizer(sandbox, mask = []) {
  return (text) => {
    let out = text;
    // A Windows path inside JSON (inside JSON) has its backslashes doubled each time.
    for (let root = sandbox.root, depth = 0; depth < 4; depth += 1, root = root.replaceAll("\\", "\\\\")) out = out.replaceAll(root, "<ROOT>");
    out = out.replaceAll(sandbox.root.replace(/^([A-Z]):/i, (_, drive) => `/mnt/${drive.toLowerCase()}`).replaceAll("\\", "/"), "<ROOT>"); // {cwd_posix}
    out = out.replace(/\br-\d{17}-[0-9a-f]{8}\b/g, "<RUN>");
    out = out.replace(/\bplan_[0-9A-HJKMNP-TV-Z]{26}\b/g, "<PLAN>");
    out = out.replace(/\bxp_\d{8}T\d{6}_[0-9a-f]{4}\b/g, "<XPLAN>");
    // Fixture times are whole seconds before 2026-02; the clock is always later than that.
    out = out.replace(/\b20\d\d-\d\d-\d\dT\d\d:\d\d:\d\d\.\d{3}Z\b/g, (time) => (time < "2026-02" ? time : "<NOW>"));
    out = out.replace(/(\\?"durationMs\\?":\s*)\d+(\.\d+)?/g, "$1<MS>");
    out = out.replace(/^( {2}[✔✘–!] t-[0-9a-f]{12} )\d+(\.\d+)?ms$/gm, "$1<MS>");
    out = out.replace(/^(\s*- [✔✘–!] `t-[0-9a-f]{12}`.*|\s*[✔✘–!] t-[0-9a-f]{12} .*)\(\d+(\.\d+)?ms\)$/gm, "$1(<MS>)");
    // node:sqlite announces itself on stderr; the C++ edition has nothing to announce.
    out = out.replace(/^\(node:\d+\) ExperimentalWarning: SQLite .*\n(\(Use `node --trace-warnings .*\n)?/gm, "");
    for (const [pattern, replacement] of mask) out = out.replace(pattern, replacement);
    return out;
  };
}

/** Files below `path` (relative to the sandbox) as text; runs.sqlite becomes its rows. */
export function capture(sandbox, path, normalize) {
  const full = resolve(sandbox.root, path);
  if (!existsSync(full)) return { [path]: null };
  if (!statSync(full).isDirectory()) return { [normalize(path)]: normalize(content(full)) };
  const found = {};
  for (const entry of readdirSync(full, { withFileTypes: true }).sort((a, b) => (a.name < b.name ? -1 : 1))) {
    if (entry.name === ".git" || /\.sqlite-(wal|shm)$/.test(entry.name)) continue;
    Object.assign(found, capture(sandbox, relative(sandbox.root, join(full, entry.name)), normalize));
  }
  return found;
}

function content(path) {
  // The Anatomia stand-in's log: independent lookups may run in any order.
  if (path.endsWith("calls.jsonl")) return readFileSync(path, "utf8").split("\n").sort().join("\n");
  if (!path.endsWith(".sqlite")) return readFileSync(path, "utf8");
  const database = new DatabaseSync(path, { readOnly: true });
  try {
    const schema = database.prepare("SELECT sql FROM sqlite_master WHERE sql IS NOT NULL ORDER BY name").all().map((row) => row.sql);
    const rows = database.prepare("SELECT * FROM runs ORDER BY started_at, run_id").all();
    return JSON.stringify({ schema, rows }, null, 2);
  } finally {
    database.close();
  }
}
