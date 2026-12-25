import { createServer } from "node:http";

/** A loopback service that records requests in requests.json; `replies` maps "METHOD path" to [status, body]. */
export async function service(box, replies) {
  box.requests = [];
  // What flag sends to Revisor. Cases without it set it to "".
  box.env.AUGUR_REVISOR_TOKEN = "revisor-token";
  box.server = createServer((request, response) => {
    const chunks = [];
    request.on("data", (chunk) => chunks.push(chunk));
    request.on("end", () => {
      const key = `${request.method} ${request.url}`;
      box.requests.push({ key, origin: request.headers.origin ?? null, type: request.headers["content-type"] ?? null, ...(request.headers.authorization === undefined ? {} : { authorization: request.headers.authorization }), body: Buffer.concat(chunks).toString("utf8") });
      box.write("requests.json", box.requests);
      const [status, body] = replies[key] ?? [404, { error: "no route" }];
      response.writeHead(status, { "content-type": "application/json" });
      response.end(JSON.stringify(body));
    });
  });
  await new Promise((done) => box.server.listen(0, "127.0.0.1", done));
  return `http://127.0.0.1:${box.server.address().port}`;
}
/** For a case's `teardown`. */
export const closeService = (box) => new Promise((done) => (box.server === undefined ? done() : box.server.close(done)));
/** For a case's `mask`: the port is chosen by the system. */
export const portMask = [[/127\.0\.0\.1:\d+/g, "127.0.0.1:<PORT>"]];
