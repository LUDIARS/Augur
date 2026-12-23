// The stdio MCP server: one JSON-RPC document per line.
import { testId } from "../lib/sandbox.mjs";

const request = (id, method, params = {}) => ({ jsonrpc: "2.0", id, method, params });
const session = (...messages) => [
  request(0, "initialize", { protocolVersion: "2025-06-18", capabilities: {}, clientInfo: { name: "parity", version: "1" } }),
  { jsonrpc: "2.0", method: "notifications/initialized" },
  ...messages,
].map((message) => `${JSON.stringify(message)}\n`).join("");
const call = (id, name, args) => request(id, "tools/call", { name, arguments: args });
const mcp = (name, ...messages) => ({ name, argv: ["mcp"], stdin: session(...messages), setup: (box) => box.repository(), files: ["repo/.augur/tests.jsonl", "data"] });

export default [
  mcp("handshake"),
  mcp("tools and resources", request(1, "tools/list"), request(2, "resources/templates/list"), request(3, "resources/list")),
  mcp("unknown method", request(1, "nope/nope")),
  mcp("unknown tool", call(1, "augur_nope", {})),
  mcp("list", call(1, "augur_tests_list", { repoPath: "." })),
  mcp("list with a wrong type", call(1, "augur_tests_list", { repoPath: 3 })),
  mcp("run", call(1, "augur_tests_run", { repoPath: ".", bundle: `ids:${testId("test/example.test.ts", "suite works")}` })),
  mcp("runs", call(1, "augur_tests_runs", {})),
  mcp("unconfigured repository", call(1, "augur_tests_list", { repository: "No/Such" })),
];
