// augur chain を本物のプロセスとして起動し、行を読む側。試験の .mjs が共に使う。
import { spawn } from "node:child_process";
import { createInterface } from "node:readline";

export const request = (fields, ctx = {}) =>
  `${JSON.stringify({ ...fields, ctx: { chain: "c-1", call: "1", unitLimit: 256, ...ctx } })}\n`;
export const cancel = `${JSON.stringify({ type: "cancel", cancelId: "x-1", reason: "user" })}\n`;

export function start(program, args = [], options = {}) {
  const child = spawn(program, args, { stdio: ["pipe", "pipe", "pipe"], ...options });
  child.stdin.on("error", () => {});
  const lines = [];
  const waiting = [];
  createInterface({ input: child.stdout }).on("line", (line) => {
    lines.push(JSON.parse(line));
    for (const resolve of waiting.splice(0)) resolve();
  });
  let errors = "";
  child.stderr.on("data", (chunk) => { errors += chunk; });
  const ended = new Promise((resolve, reject) => {
    child.on("error", reject);
    child.on("close", resolve);
  });
  const until = async (ready) => {
    while (!ready(lines)) await new Promise((resolve) => waiting.push(resolve));
  };
  return { child, lines, ended, until, errors: () => errors };
}

/** 行を重ねた、最後の姿。units は番号から引く。 */
export function whole(lines) {
  const units = {};
  let state, data;
  for (const { envelope } of lines) {
    for (const row of envelope.trace) units[row.unit] = row;
    state = envelope.chainState;
    data = envelope.data ?? data;
  }
  return { state, data, units };
}

/** "名前/key" から、状態か失敗の理由。 */
export const outline = (units) => Object.fromEntries(Object.values(units).map((row) =>
  [row.key === undefined ? row.name : `${row.name}/${row.key}`, row.error?.kind ?? row.status]));

export async function check(name, body, limit = 40_000) {
  let timer;
  const late = new Promise((_, reject) => { timer = setTimeout(() => reject(new Error(`${name} took too long`)), limit); });
  await Promise.race([body(), late]).finally(() => clearTimeout(timer));
  process.stdout.write(`ok - ${name}\n`);
}
