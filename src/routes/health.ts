import { Hono } from "hono";

/** The older form of the health check. Kept for callers that still use it. */
export const healthRoute = new Hono().get("/health", (c) => c.json({ status: "ok" }));

/**
 * The health check every LUDIARS service answers in the same form (RULE_SRE §2).
 * The version is the one Excubitor started this process with, not the one on
 * disk: comparing the two is how a service that was updated but not restarted
 * is found.
 */
export function createApiHealthRoute(env: NodeJS.ProcessEnv = process.env): Hono {
  const body = { ok: true, service: "augur", version: env.EXCUBITOR_SERVICE_VERSION || "unknown" };
  return new Hono().get("/health", (c) => c.json(body));
}
