import { spawnSync } from 'node:child_process';
import { chmodSync, cpSync, mkdirSync, mkdtempSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { describe, expect, it } from 'vitest';

// bin/augur.mjs chooses between the Node and the C++ edition
// (spec/plan/2026-12-23-cpp-migration.md). Both editions are stand-ins here.

const launcher = fileURLToPath(new URL('../../bin/augur.mjs', import.meta.url));

function install(options: { commands?: unknown; executable?: boolean; exit?: number }) {
  const root = mkdtempSync(join(tmpdir(), 'augur-launcher-'));
  const bin = join(root, 'bin');
  mkdirSync(bin);
  cpSync(launcher, join(bin, 'augur.mjs'));
  writeFileSync(join(bin, 'augur-node.mjs'), 'process.stdout.write(`node ${process.argv.slice(2).join(" ")}`);\n');
  if (options.commands !== undefined) writeFileSync(join(bin, 'native.json'), JSON.stringify({ commands: options.commands }));
  if (options.executable !== false) {
    const path = join(bin, 'augur');
    writeFileSync(path, `#!/bin/sh\nprintf 'native %s home=%s in=%s' "$*" "$AUGUR_HOME" "$(cat)"\nexit ${options.exit ?? 0}\n`);
    chmodSync(path, 0o755);
  }
  return root;
}

function run(root: string, argv: string[], env: Record<string, string> = {}) {
  const result = spawnSync(process.execPath, [join(root, 'bin', 'augur.mjs'), ...argv], {
    encoding: 'utf8',
    input: 'stdin',
    env: { ...process.env, ...env },
  });
  return { status: result.status, stdout: result.stdout };
}

describe.skipIf(process.platform === 'win32')('entry point edition choice', () => {
  it('runs a listed command in the C++ edition with stdin, arguments and its exit code', () => {
    const root = install({ commands: ['plan'], exit: 3 });
    expect(run(root, ['plan', '--kind', 'bug_fix'])).toEqual({ status: 3, stdout: `native plan --kind bug_fix home=${resolve(root)} in=stdin` });
  });

  it('names tests verbs separately', () => {
    const root = install({ commands: ['tests list'] });
    expect(run(root, ['tests', 'list']).stdout).toMatch(/^native tests list/);
    expect(run(root, ['tests', 'run']).stdout).toBe('node tests run');
  });

  it.each([
    ['an unlisted command', { commands: ['plan'] }, ['mcp'], {}],
    ['no list', {}, ['plan'], {}],
    ['a malformed list', { commands: 'plan' }, ['plan'], {}],
    ['no executable', { commands: ['plan'], executable: false }, ['plan'], {}],
    ['AUGUR_ENGINE=node', { commands: ['plan'] }, ['plan'], { AUGUR_ENGINE: 'node' }],
  ])('falls back to the Node edition for %s', (_name, options, argv, env) => {
    expect(run(install(options), argv, env)).toEqual({ status: 0, stdout: `node ${argv.join(' ')}` });
  });
});
