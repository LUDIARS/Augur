#!/usr/bin/env node
// Runs every case in cases/ and compares stdout, stderr, the exit code and the files each case
// names with what the Node edition produced (golden/<unit>.json).
//
//   node native/parity/run.mjs --native <augur executable>   C++ edition against the golden files
//   node native/parity/run.mjs --node                        Node edition against them: are they current and stable?
//   node native/parity/run.mjs --record                      rewrite them from the Node edition
//   options: [--unit planning] [--ported] [--case text] [--jobs n] [--verbose] [--keep]
//   --ported keeps the units whose case file says `export const ported = true` (what CI checks)
//
// A command the C++ edition hands to the Node edition would agree with it trivially, so the
// hand-over is switched off (AUGUR_NO_HANDOVER) unless the case says `handover: true`.
import { spawn } from "node:child_process";
import { existsSync, mkdirSync, readFileSync, readdirSync, rmSync, writeFileSync } from "node:fs";
import { availableParallelism } from "node:os";
import { join, resolve } from "node:path";
import { capture, normalizer } from "./lib/normalize.mjs";
import { augurRoot, Sandbox } from "./lib/sandbox.mjs";

const options = parseOptions(process.argv.slice(2));
const edition = options.native === undefined
  ? [process.execPath, join(augurRoot, "bin", "augur-node.mjs")]
  : [resolve(options.native)];
const goldenPath = (unit) => new URL(`./golden/${unit}.json`, import.meta.url);

const cases = [];
for (const file of readdirSync(new URL("./cases/", import.meta.url)).filter((name) => name.endsWith(".mjs")).sort()) {
  const unit = file.slice(0, -4);
  if (options.unit !== undefined && options.unit !== unit) continue;
  const module = await import(`./cases/${file}`);
  if (options.ported && module.ported !== true) continue;
  for (const item of module.default) cases.push({ ...item, unit });
}
const selected = cases.filter((item) => options.case === undefined || item.name.includes(options.case));
const names = new Set(selected.map((item) => `${item.unit}/${item.name}`));
if (names.size !== selected.length) throw new Error("two cases share a name");
if (selected.length === 0) throw new Error("no case matches");

const units = [...new Set(selected.map((item) => item.unit))];
const golden = Object.fromEntries(units.map((unit) => [unit, existsSync(goldenPath(unit)) ? JSON.parse(readFileSync(goldenPath(unit), "utf8")) : {}]));
const failures = [];
const queue = [...selected];
await Promise.all(Array.from({ length: options.jobs }, async () => {
  for (let item = queue.shift(); item !== undefined; item = queue.shift()) {
    const actual = await observe(item).catch((error) => ({ "case failed": error.message }));
    if (options.record) {
      golden[item.unit][item.name] = actual;
      if ("case failed" in actual) failures.push({ item, differences: [actual["case failed"]] });
      continue;
    }
    const expected = golden[item.unit][item.name];
    const differences = expected === undefined ? ["no golden output; run --record"] : compare(expected, actual);
    if (differences.length > 0) failures.push({ item, differences });
    if (options.verbose) process.stdout.write(`${differences.length === 0 ? "ok  " : "DIFF"} ${item.unit}/${item.name}\n`);
  }
}));

if (options.record) {
  mkdirSync(new URL("./golden/", import.meta.url), { recursive: true });
  for (const unit of units) {
    // Case order of the case file; cases that no longer exist are dropped.
    const known = cases.filter((item) => item.unit === unit && golden[unit][item.name] !== undefined);
    writeFileSync(goldenPath(unit), `${JSON.stringify(Object.fromEntries(known.map((item) => [item.name, golden[unit][item.name]])), null, 1)}\n`);
  }
  for (const { item, differences } of failures) process.stdout.write(`cannot run ${item.unit}/${item.name}: ${differences[0]}\n`);
  process.stdout.write(`recorded ${selected.length - failures.length}/${selected.length} cases\n`);
  process.exit(failures.length === 0 ? 0 : 1);
}

for (const { item, differences } of failures.sort((a, b) => (a.item.name < b.item.name ? -1 : 1))) {
  process.stdout.write(`\n✘ ${item.unit}/${item.name}\n${differences.map((line) => `  ${line}`).join("\n")}\n`);
}
const byUnit = Map.groupBy(selected, (item) => item.unit);
for (const [unit, items] of byUnit) {
  const failed = failures.filter((failure) => failure.item.unit === unit).length;
  process.stdout.write(`${unit}: ${items.length - failed}/${items.length} identical\n`);
}
process.exitCode = failures.length === 0 ? 0 : 1;

async function observe(item) {
  const sandbox = new Sandbox();
  try {
    const context = (await item.setup?.(sandbox)) ?? {};
    const steps = item.steps ?? [{ argv: item.argv, stdin: item.stdin }];
    const normalize = normalizer(sandbox, item.mask);
    const observed = {};
    let previous = "";
    for (const [index, step] of steps.entries()) {
      const argv = typeof step.argv === "function" ? step.argv(sandbox, { ...context, previous }) : step.argv;
      const result = await execute([...edition, ...argv], {
        cwd: resolve(sandbox.root, item.cwd ?? "repo"),
        env: { ...sandbox.env, ...(item.handover ? {} : { AUGUR_NO_HANDOVER: "1" }), ...item.env },
        stdin: step.stdin ?? "",
      });
      previous = result.stdout;
      const label = steps.length === 1 ? "" : `[${index}] `;
      observed[`${label}exit`] = String(result.code);
      const stdout = normalize(result.stdout);
      observed[`${label}stdout`] = item.unordered ? stdout.split("\n").sort().join("\n") : stdout;
      observed[`${label}stderr`] = normalize(result.stderr);
    }
    for (const path of item.files ?? []) {
      for (const [name, text] of Object.entries(capture(sandbox, path, normalize))) observed[`file ${name}`] = text;
    }
    return observed;
  } finally {
    await item.teardown?.(sandbox);
    if (!options.keep) rmSync(sandbox.root, { recursive: true, force: true });
  }
}

function execute([command, ...argv], { cwd, env, stdin }) {
  return new Promise((done, reject) => {
    const child = spawn(command, argv, { cwd, env, stdio: ["pipe", "pipe", "pipe"] });
    const out = [], err = [];
    const timer = setTimeout(() => child.kill("SIGKILL"), 60_000);
    child.stdout.on("data", (chunk) => out.push(chunk));
    child.stderr.on("data", (chunk) => err.push(chunk));
    child.on("error", reject);
    child.stdin.on("error", () => {}); // the child may exit without reading
    child.on("close", (code, signal) => {
      clearTimeout(timer);
      done({ code: code ?? signal, stdout: Buffer.concat(out).toString("utf8"), stderr: Buffer.concat(err).toString("utf8") });
    });
    child.stdin.end(stdin);
  });
}

function compare(expected, actual) {
  const lines = [];
  for (const key of new Set([...Object.keys(expected), ...Object.keys(actual)])) {
    if (expected[key] === actual[key]) continue;
    lines.push(`${key}:`, ...firstDifference(expected[key], actual[key]));
  }
  return lines;
}

function firstDifference(expected, actual) {
  if (typeof expected !== "string" || typeof actual !== "string") return [`  golden: ${expected ?? "(missing)"}`, `  actual: ${actual ?? "(missing)"}`];
  const left = expected.split("\n"), right = actual.split("\n");
  let at = 0;
  while (at < left.length && left[at] === right[at]) at += 1;
  const show = (lines) => (lines[at] === undefined ? "(end)" : JSON.stringify(lines[at].slice(0, 400)));
  return [`  line ${at + 1}`, `  golden: ${show(left)}`, `  actual: ${show(right)}`];
}

function parseOptions(argv) {
  const out = { jobs: Math.max(1, Math.floor(availableParallelism() / 2)), ported: false, node: false, record: false, keep: false, verbose: false };
  for (let index = 0; index < argv.length; index += 1) {
    const name = argv[index].replace(/^--/, "");
    if (typeof out[name] === "boolean") out[name] = true;
    else if (["native", "unit", "case", "jobs"].includes(name) && argv[index + 1] !== undefined) out[name] = argv[++index];
    else throw new Error(`unknown option ${argv[index]}`);
  }
  out.jobs = Number(out.jobs);
  if ([out.node, out.record, out.native !== undefined].filter(Boolean).length !== 1) {
    throw new Error("choose one of --native <executable>, --node or --record");
  }
  return out;
}
