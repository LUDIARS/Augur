// A throwaway workspace per case and engine: the target repository, Augur's data directory,
// stand-ins for Anatomia and the Claude CLI. Everything is generated, so both editions start
// from the same bytes and no real repository is touched.
import { execFileSync } from "node:child_process";
import { chmodSync, cpSync, mkdirSync, mkdtempSync, readFileSync, realpathSync, writeFileSync } from "node:fs";
import { createHash } from "node:crypto";
import { tmpdir } from "node:os";
import { delimiter, dirname, join, resolve } from "node:path";
import { fileURLToPath } from "node:url";

export const augurRoot = resolve(dirname(fileURLToPath(import.meta.url)), "..", "..", "..");
export const REPOSITORY = "Example/Repo";
const FIXED_DATE = "2026-01-02T03:04:05Z";
// Windows programs (sockets, node, git) do not start without these.
const WINDOWS = ["SystemRoot", "ComSpec", "PATHEXT", "TEMP", "TMP", "USERPROFILE"];

export function testId(file, name, repository = REPOSITORY) {
  return `t-${createHash("sha1").update(`${repository}\n${file}\n${name}`).digest("hex").slice(0, 12)}`;
}

/** A ledger line; the id is derived, so overriding file or name keeps the record valid. */
export function record(overrides = {}) {
  const base = {
    repository: REPOSITORY,
    name: "suite works",
    file: "test/example.test.ts",
    runner: "vitest",
    kind: "assurance",
    domains: { business: ["feature"], program: ["domain-logic/example"] },
    anchors: ["anchor-a"],
    origin: { type: "manual", ref: "", authoredBy: "human" },
    runtime: false,
    always: false,
    status: "active",
    createdAt: "2026-01-01T00:00:00.000Z",
    passStreak: 3,
    runs: 4,
    ...overrides,
  };
  return { id: testId(base.file, base.name, base.repository), ...base };
}

export class Sandbox {
  constructor() {
    this.root = realpathSync(mkdtempSync(join(tmpdir(), "augur-parity-")));
    this.repo = join(this.root, "repo");
    this.data = join(this.root, "data");
    this.logs = join(this.root, "logs");
    this.bin = join(this.root, "bin");
    for (const path of [this.repo, this.data, this.logs, this.bin]) mkdirSync(path, { recursive: true });
    this.env = {
      ...(process.platform === "win32" ? Object.fromEntries(WINDOWS.flatMap((name) => (process.env[name] === undefined ? [] : [[name, process.env[name]]]))) : {}),
      PATH: `${this.bin}${delimiter}${process.env.PATH}`,
      HOME: this.root,
      LANG: "C.UTF-8",
      TZ: "UTC",
      AUGUR_HOME: augurRoot,
      AUGUR_DATA_DIR: this.data,
      AUGUR_ANATOMIA_DIR: join(this.root, "Anatomia"),
      ARS_ROOT: this.root,
      GIT_CONFIG_NOSYSTEM: "1",
      GIT_AUTHOR_NAME: "parity", GIT_AUTHOR_EMAIL: "parity@example.invalid", GIT_AUTHOR_DATE: FIXED_DATE,
      GIT_COMMITTER_NAME: "parity", GIT_COMMITTER_EMAIL: "parity@example.invalid", GIT_COMMITTER_DATE: FIXED_DATE,
    };
  }

  write(path, content) {
    const full = resolve(this.root, path);
    mkdirSync(dirname(full), { recursive: true });
    writeFileSync(full, typeof content === "string" ? content : `${JSON.stringify(content, null, 2)}\n`);
    return full;
  }

  read(path) {
    return readFileSync(resolve(this.root, path), "utf8");
  }

  git(...args) {
    return execFileSync("git", args, { cwd: this.repo, env: this.env, encoding: "utf8" }).trim();
  }

  /** Commit everything in the repository; dates are fixed, so the sha is the same every time. */
  commit(message = "fixture") {
    if (!this.initialised) {
      this.git("init", "-q", "-b", "main");
      this.initialised = true;
    }
    this.git("add", "-A");
    this.git("commit", "-q", "--allow-empty", "-m", message);
    return this.git("rev-parse", "HEAD");
  }

  testsConfig(overrides = {}) {
    this.write("repo/.augur/tests.config.json", {
      version: 1,
      repository: REPOSITORY,
      defaultBus: "local",
      runners: { vitest: { command: ["node", "tools/fake-vitest.mjs"] }, command: {} },
      timeoutMs: 20000,
      ...overrides,
    });
  }

  ledger(records) {
    this.write("repo/.augur/tests.jsonl", records.length === 0 ? "" : `${records.map((item) => JSON.stringify(item)).join("\n")}\n`);
  }

  /** A stand-in for vitest: prints tools/vitest-report.json with absolute file names, exits with its `exit`. */
  fakeVitest({ exit = 0, files = [], raw } = {}) {
    this.write("repo/tools/vitest-report.json", { exit, files, raw });
    this.write("repo/tools/fake-vitest.mjs", [
      'import { readFileSync } from "node:fs";',
      'import { resolve } from "node:path";',
      'const spec = JSON.parse(readFileSync(new URL("./vitest-report.json", import.meta.url), "utf8"));',
      "process.stdout.write(spec.raw ?? JSON.stringify({ testResults: spec.files.map((f) => ({ ...f, name: resolve(f.name) })) }));",
      "process.exitCode = spec.exit;",
      "",
    ].join("\n"));
  }

  /** The usual repository: one vitest entry that passes and one command entry. */
  repository({ records, ...config } = {}) {
    const ledger = records ?? [
      record(),
      record({ name: "command passes", file: "test/command.txt", runner: "command", command: ["node", "-e", "process.stdout.write('ok')"], domains: { business: [], program: ["shared:tools"] }, anchors: [] }),
    ];
    this.write("repo/test/example.test.ts", "export {};\n");
    this.write("repo/test/command.txt", "command\n");
    this.testsConfig(config);
    this.ledger(ledger);
    this.fakeVitest({ files: [{ name: "test/example.test.ts", status: "passed", assertionResults: [{ fullName: "suite works", status: "passed", duration: 7 }] }] });
    return this.commit();
  }

  /** Answers for `node <Anatomia>/bin/anatomia.mjs <command> …`, by command ("domains program" for two words). */
  anatomia(answers) {
    this.write("Anatomia/answers.json", answers);
    this.write("Anatomia/bin/anatomia.mjs", [
      'import { appendFileSync, readFileSync } from "node:fs";',
      'const root = new URL("..", import.meta.url);',
      'const answers = JSON.parse(readFileSync(new URL("answers.json", root), "utf8"));',
      "const args = process.argv.slice(2);",
      'appendFileSync(new URL("calls.jsonl", root), `${JSON.stringify(args)}\\n`);',
      'const answer = answers[`${args[0]} ${args[1]}`] ?? answers[args[0]];',
      'if (answer === undefined) { process.stderr.write(`no answer for ${args.join(" ")}`); process.exit(3); }',
      "process.stdout.write(JSON.stringify(answer));",
      "",
    ].join("\n"));
  }

  /** A `claude` on PATH that answers with `response` and records its argv and prompt. */
  claude(response) {
    this.write("bin/claude-response.txt", typeof response === "string" ? response : JSON.stringify(response));
    const path = this.write("bin/claude", [
      "#!/usr/bin/env node",
      'const fs = require("node:fs");',
      'const prompt = fs.readFileSync(0, "utf8");',
      'fs.appendFileSync(`${__dirname}/claude-calls.jsonl`, `${JSON.stringify({ argv: process.argv.slice(2), prompt })}\\n`);',
      'process.stdout.write(fs.readFileSync(`${__dirname}/claude-response.txt`, "utf8"));',
      "",
    ].join("\n"));
    chmodSync(path, 0o755);
  }

  copy(from, to) {
    cpSync(resolve(augurRoot, from), resolve(this.root, to), { recursive: true });
  }
}
