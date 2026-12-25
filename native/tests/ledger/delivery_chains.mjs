// augur chain の test.flag.send と test.evidence.publish を、本物の augur と、この PC の中の
// 身代わりの Revisor・Praeforma で確かめる (spec/interface/test-operations.md の受け入れケース)。
// CTest の ledger.delivery_chains が起動する。
//   node native/tests/ledger/delivery_chains.mjs <augur の実行ファイル>
import assert from "node:assert/strict";
import { spawnSync } from "node:child_process";
import { rmSync } from "node:fs";
import { createServer } from "node:http";
import { resolve } from "node:path";
import { record, Sandbox } from "../../parity/lib/sandbox.mjs";
import { cancel, check, outline, request, start, whole } from "../app/chain_client.mjs";

const augur = resolve(process.argv[2]);
const wait = (ms) => new Promise((done) => setTimeout(done, ms));

/** `answer(key, body)` returns [status, body]; every request is kept in `asked`. */
async function inBox(options, answer, body) {
  const box = new Sandbox();
  const asked = [];
  const server = createServer(async (incoming, response) => {
    let text = "";
    for await (const chunk of incoming) text += chunk;
    const key = `${incoming.method} ${incoming.url}`;
    asked.push({ key, body: text === "" ? undefined : JSON.parse(text), token: incoming.headers.authorization });
    const [status, value] = await answer(key, asked);
    response.writeHead(status, { "content-type": typeof value === "string" ? "text/plain" : "application/json" });
    response.end(typeof value === "string" ? value : JSON.stringify(value));
  });
  await new Promise((done) => server.listen(0, "127.0.0.1", done));
  const url = `http://127.0.0.1:${server.address().port}`;
  Object.assign(box.env, { AUGUR_REVISOR_URL: url, AUGUR_REVISOR_TOKEN: "revisor-token" });
  try {
    box.repository(options);
    const cli = (...argv) => {
      const ran = spawnSync(augur, ["tests", ...argv, "--json"], { cwd: box.repo, env: box.env, encoding: "utf8" });
      return JSON.parse(ran.stdout);
    };
    const run = cli("run", "--bundle", "all").runId;
    await body({ box, url, asked, cli, run });
  } finally {
    await new Promise((done) => { server.close(done); server.closeAllConnections(); });
    rmSync(box.root, { recursive: true, force: true, maxRetries: 5, retryDelay: 200 });
  }
}
const open = (box, operation, fields, ctx) => {
  const running = start(augur, ["chain", operation], { cwd: box.repo, env: box.env });
  running.child.stdin.write(request(fields, ctx));
  return running;
};
async function call(box, operation, fields, ctx) {
  const running = open(box, operation, fields, ctx);
  const code = await running.ended;
  return { code, lines: running.lines, errors: running.errors(), ...(running.lines[0]?.envelope ? whole(running.lines) : {}) };
}
const passing = (name, extra = {}) => record({
  name, file: "test/command.txt", runner: "command", command: [process.execPath, "-e", ""], anchors: [], ...extra,
});
const accept = ({ cli, run }) => cli("verdict", run, "--accept", "--by", "neco");

const verification = "POST /v1/local-prs/pr-1/verification";
const revisor = (send) => (key) => {
  if (key.startsWith("GET /v1/local-prs?")) return [200, { items: [{ id: "pr-1", number: 12 }] }];
  return key === verification ? send() : [404, "no route"];
};

await check("test.flag.send resolves the number, sends the verdict and marks the run", () => inBox({ records: [passing("a")] }, revisor(() => [200, { pullRequest: {} }]), async (at) => {
  accept(at);
  const sent = await call(at.box, "test.flag.send", { run: at.run, pullRequest: "#12" });
  assert.equal(sent.state, "succeeded", sent.errors);
  assert.deepEqual(sent.data, { pullRequest: "pr-1" });
  assert.deepEqual(outline(sent.units), { "test-flag": "succeeded", check: "succeeded", resolve: "succeeded", send: "succeeded", record: "succeeded" });
  assert.deepEqual(sent.units["1.1"].result, { total: 1, passed: 1 });
  assert.equal(sent.units["1.3"].effect, "committed");
  assert.deepEqual([at.asked.at(-1).body.runId, at.asked.at(-1).token], [at.run, "Bearer revisor-token"]);
  const kept = at.cli("report", at.run);
  assert.equal(JSON.stringify(kept).includes('"outcome":"ok"'), true);
  assert.ok(!JSON.stringify(sent.lines).includes("revisor-token"));

  const direct = await call(at.box, "test.flag.send", { run: at.run, pullRequest: "pr-1" });
  assert.deepEqual(Object.keys(outline(direct.units)), ["test-flag", "check", "send", "record"]);
}));

await check("nothing is sent before a verdict, and each reason has its own name", () => inBox({ records: [passing("a")] }, revisor(() => [200, {}]), async (at) => {
  const reason = async (fields) => {
    const sent = await call(at.box, "test.flag.send", { run: at.run, pullRequest: "#12", ...fields });
    assert.equal(sent.state, "failed");
    return sent.units["1.1"].error.kind;
  };
  assert.equal(await reason({ run: "r-none" }), "run-not-found");
  assert.equal(await reason({}), "verdict-missing");
  at.cli("verdict", at.run, "--reject", "--by", "neco");
  assert.equal(await reason({}), "verdict-rejected");
  accept(at);
  at.box.env.AUGUR_REVISOR_TOKEN = "";
  assert.equal(await reason({}), "revisor-token-missing");
  at.box.env.AUGUR_REVISOR_TOKEN = "revisor-token";
  at.box.env.AUGUR_REVISOR_URL = "http://revisor.example.invalid";
  assert.equal(await reason({}), "revisor-not-local");
  assert.deepEqual(at.asked, []);
  const long = await call(at.box, "test.flag.send", { run: at.run, pullRequest: "x".repeat(257) });
  assert.equal(long.lines[0].code, "AUGUR_INVALID_ARGUMENT");
}));

await check("Revisor's refusals leave the run unmarked", async () => {
  const replies = [
    [[409, { error: { code: "stale_head", message: "head moved" } }], "revisor-refused", false],
    [[503, { error: { code: "busy" } }], "revisor-unavailable", true],
    [[404, "not here"], "revisor-unsupported", false],
  ];
  let reply;
  await inBox({ records: [passing("a")] }, revisor(() => reply), async (at) => {
    accept(at);
    for (const [next, kind, retryable] of replies) {
      reply = next;
      const sent = await call(at.box, "test.flag.send", { run: at.run, pullRequest: "pr-1" });
      assert.deepEqual([sent.state, sent.units["1.2"].error, sent.units["1.3"]], ["failed", { kind, retryable }, undefined]);
    }
    const unknown = await call(at.box, "test.flag.send", { run: at.run, pullRequest: "#13" });
    assert.equal(unknown.units["1.2"].error.kind, "pull-request-not-found");
    assert.ok(!JSON.stringify(at.cli("report", at.run)).includes('"flag"'));
  });
});

await check("a cancel while sending still waits for the answer and keeps the mark", () => inBox({ records: [passing("a")] }, revisor(async () => { await wait(1500); return [200, {}]; }), async (at) => {
  accept(at);
  const running = open(at.box, "test.flag.send", { run: at.run, pullRequest: "pr-1" }, { waitMs: 200 });
  while (at.asked.length === 0) await wait(20);
  running.child.stdin.write(cancel);
  assert.equal(await running.ended, 0);
  const seen = whole(running.lines);
  assert.equal(outline(seen.units).send, "succeeded");
  assert.ok(JSON.stringify(at.cli("report", at.run)).includes('"outcome":"ok"'));
}));

// ---- Praeforma
const scenario = (name) => `/api/projects/p-1/ux-design/scenarios/${name}`;
const workspace = [200, { workspace: { scenario: { revision: 7 }, useCases: [] } }];
const mapping = (url, scenarios) => ({ baseUrl: url, projectId: "p-1", sourceProjectKey: "Cc", scenarios: Object.fromEntries(scenarios.map((id) => [id, { scenarioId: id, useCaseId: null }])) });
const many = (count) => Array.from({ length: count }, (_, at) => passing(`t${at}`, { uxRefs: ["UX-1"] }));

await check("test.evidence.publish posts only what is missing, and says which failed", () => {
  let refuse = true;
  let given = 0;
  return inBox({ records: [passing("a", { uxRefs: ["UX-1", "UX-2", "UX-9"] })] }, (key) => {
    if (key.startsWith("GET ")) return workspace;
    if (refuse && key.includes("UX-2")) return [409, { error: "stale" }];
    return [201, { evidence: { id: `e-${++given}` } }];
  }, async (at) => {
    at.box.write("repo/.augur/praeforma.json", mapping(at.url, ["UX-1", "UX-2"]));
    const dry = await call(at.box, "test.evidence.publish", { run: at.run, dryRun: true });
    assert.deepEqual([dry.state, dry.data], ["succeeded", { posted: 0, already: 0, unresolved: ["UX-9"] }], dry.errors);
    assert.deepEqual(Object.keys(outline(dry.units)).sort(), ["resolve", "test-evidence", "workspace/UX-1", "workspace/UX-2", "workspaces"]);
    assert.ok(at.asked.every(({ key }) => key.startsWith("GET ")));

    const first = await call(at.box, "test.evidence.publish", { run: at.run });
    assert.equal(first.state, "failed");
    assert.deepEqual(first.units["1"].error, { kind: "posts-incomplete", retryable: true });
    assert.deepEqual([first.units["1.3"].result, first.units["1.3"].effect], [{ posted: 1 }, "partial"]);
    const posts = Object.values(first.units).filter((row) => row.name === "post");
    assert.deepEqual(posts.map((row) => row.error?.kind ?? row.result.evidenceId).sort(), ["e-1", "praeforma-refused"]);

    refuse = false;
    at.asked.length = 0;
    const again = await call(at.box, "test.evidence.publish", { run: at.run, repo: at.box.repo });
    assert.deepEqual([again.state, again.data], ["succeeded", { posted: 1, already: 1, unresolved: ["UX-9"] }], again.errors);
    assert.deepEqual(at.asked.map(({ key }) => key), [`GET ${scenario("UX-2")}/workspace`, `POST ${scenario("UX-2")}/evidence`]);
    // 今の CLI から見ても、もう登録してある
    assert.equal(at.cli("evidence", at.run).skipped, 2);
  });
});

await check("sixty posts run four at a time, and cancel keeps what was posted", () => {
  let busy = 0, most = 0, given = 0;
  return inBox({ records: many(60) }, async (key) => {
    if (key.startsWith("GET ")) return workspace;
    most = Math.max(most, ++busy);
    await wait(30);
    --busy;
    return [201, { evidence: { id: `e-${++given}` } }];
  }, async (at) => {
    at.box.write("repo/.augur/praeforma.json", mapping(at.url, ["UX-1"]));
    const running = open(at.box, "test.evidence.publish", { run: at.run }, { waitMs: 1000 });
    while (given < 8) await wait(5);
    running.child.stdin.write(cancel);
    assert.equal(await running.ended, 0);
    const seen = whole(running.lines);
    assert.equal(seen.state, "cancelled");
    assert.equal(most, 4);
    const kept = given;
    assert.ok(kept < 60);
    const rest = await call(at.box, "test.evidence.publish", { run: at.run });
    assert.deepEqual([rest.state, rest.data.already, rest.data.posted], ["succeeded", kept, 60 - kept], rest.errors);
    assert.equal(given, 60);
  });
});

await check("Praeforma away, no mapping and too many posts are told apart", () => inBox({ records: many(3) }, () => [503, "down"], async (at) => {
  const missing = await call(at.box, "test.evidence.publish", { run: at.run });
  assert.equal(missing.units["1.1"].error.kind, "mapping-missing");
  at.box.write("repo/.augur/praeforma.json", mapping(at.url, ["UX-1"]));
  const away = await call(at.box, "test.evidence.publish", { run: at.run });
  assert.deepEqual([away.state, away.units["1.2.1"].error, away.units["1.2"].error.kind, away.units["1.3"].status],
    ["failed", { kind: "praeforma-unavailable", retryable: true }, "child-failed", "skipped"]);
  const other = await call(at.box, "test.evidence.publish", { run: at.run, repo: at.box.data });
  assert.equal(other.units["1.1"].error.kind, "repository-mismatch");
  // 呼ぶ側の上限に届いたら、取消ではなく上限として伝える
  const small = await call(at.box, "test.evidence.publish", { run: at.run }, { unitLimit: 4 });
  assert.equal(small.units["1.2"].error.kind, "unit-limit");
}));
