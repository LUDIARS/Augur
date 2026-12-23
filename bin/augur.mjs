#!/usr/bin/env node
// The entry point other tools invoke as `node <augurFolder>/bin/augur.mjs <cmd>`
// — no shell, no PATH assumption (spec/interface/cli.md, "Entry point").
//
// During the C++ migration this file only chooses an edition
// (spec/plan/2026-12-23-cpp-migration.md): a command listed in bin/native.json runs in the
// C++ executable when one is built, everything else runs in bin/augur-node.mjs. Taking a
// command off the list, or setting AUGUR_ENGINE=node, returns it to the Node edition.
import { spawnSync } from "node:child_process";
import { existsSync, readFileSync } from "node:fs";
import { dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

const root = resolve(dirname(fileURLToPath(import.meta.url)), "..");
const executable = process.env.AUGUR_NATIVE_BIN
  || join(root, "bin", process.platform === "win32" ? "augur.exe" : "augur");

/**
 * "tests run" for the verb table, "plan" for everything else. A flag value placed before the
 * command reads as an unknown command here, which only means the Node edition serves it.
 */
function commandName(argv) {
  const words = argv.filter((word) => !word.startsWith("--"));
  return words[0] === "tests" && words[1] !== undefined ? `tests ${words[1]}` : words[0];
}

function nativeCommands() {
  try {
    const list = JSON.parse(readFileSync(join(root, "bin", "native.json"), "utf8")).commands;
    return Array.isArray(list) ? list : [];
  } catch {
    return [];
  }
}

const argv = process.argv.slice(2);
const native = process.env.AUGUR_ENGINE !== "node"
  && nativeCommands().includes(commandName(argv))
  && existsSync(executable);

if (native) {
  const result = spawnSync(executable, argv, {
    stdio: "inherit",
    windowsHide: true,
    env: { ...process.env, AUGUR_HOME: root },
  });
  if (result.error) process.stderr.write(`error: ${result.error.message}\n`);
  // A signal leaves status null; 2 is this CLI's "unexpected internal error".
  process.exitCode = result.status ?? 2;
} else {
  await import("./augur-node.mjs");
}
