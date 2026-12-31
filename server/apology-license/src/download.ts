import { bytes, checkMethod, errorResponse, fail, hash, id, limit, now, readBody, response, unavailable, uuid, type RateLimit } from "./common";

type DownloadEnv = { AUTHORITY: Fetcher; RELEASES: R2Bucket; DOWNLOAD_LIMIT: RateLimit; DOWNLOAD_ENABLED?: string };
type Permit = { key: string; etag: string; size: number; version: string; offset: number; length: number; deadline: number };

function authority(env: DownloadEnv, method: string, payload: unknown, extraHeaders: Record<string, string> = {}) {
 return env.AUTHORITY.fetch("https://download-authority.internal/" + method, {
  method: "POST", headers: {"Content-Type": "application/json", ...extraHeaders},
  body: JSON.stringify(payload)
 });
}

async function finish(env: DownloadEnv, requestId: string, outcome: string) {
 const result = await authority(env, "finish", {request_id: requestId, outcome});
 await result.body?.cancel();
}

async function sendArchive(req: Request, env: DownloadEnv, ctx: ExecutionContext, sessionId: string, rid: string, ipKey: string) {
 const requestId = id(req.headers.get("X-Apology-Request"));
 const timestamp = req.headers.get("X-Apology-Time") ?? "";
 if (!/^\d{1,10}$/.test(timestamp)) return fail();
 const range = req.headers.get("Range") ?? "-";
 const auth = await authority(env, "authorize", {session_id: sessionId, request_id: requestId,
  timestamp: Number(timestamp), range, proof: req.headers.get("X-Apology-Proof")}, {
  "X-Download-IP-Key": ipKey, "X-Apology-Max-Retry-After": req.headers.get("X-Apology-Max-Retry-After") ?? ""
 });
 if (!auth.ok) return auth;
 const permit = await auth.json<Permit>();
 const {key, etag, size, version, offset, length, deadline} = permit;
 let streaming = false;
 try {
  if (deadline <= now()) return unavailable();
  const object = await env.RELEASES.get(key, {
   onlyIf: {etagMatches: etag}, ...(range === "-" ? {} : {range: {offset, length}})
  });
  if (!object || !("body" in object)) return unavailable();
  if (object.size !== size || object.etag !== etag || (object.storageClass && object.storageClass !== "Standard") || deadline <= now()) {
   await object.body.cancel();
   return unavailable();
  }
  const {readable, writable} = new FixedLengthStream(length);
  const abort = new AbortController();
  const timeout = setTimeout(() => abort.abort(), Math.max(0, deadline*1000-Date.now()));
  const disconnect = () => abort.abort();
  req.signal.addEventListener("abort", disconnect, {once: true});
  if (req.signal.aborted) disconnect();
  ctx.waitUntil(object.body.pipeTo(writable, {signal: abort.signal})
   .then(() => "served", () => "interrupted")
   .then(outcome => finish(env, requestId, outcome))
   .finally(() => {
    clearTimeout(timeout);
    req.signal.removeEventListener("abort", disconnect);
   }));
  streaming = true;
  const headers = new Headers({
   "Accept-Ranges": "bytes", "Content-Type": "application/zip", "Content-Length": String(length),
   "Content-Disposition": `attachment; filename="Apology-${version}.zip"`, "ETag": object.httpEtag,
   "Cache-Control": "private, no-store, no-transform", "X-Content-Type-Options": "nosniff", "X-Request-Id": rid
  });
  if (range !== "-") headers.set("Content-Range", `bytes ${offset}-${offset+length-1}/${size}`);
  return new Response(readable, {status: range === "-" ? 200 : 206, headers});
 } finally {
  if (!streaming) ctx.waitUntil(finish(env, requestId, "storage_error"));
 }
}

export default {
 async fetch(req: Request, env: DownloadEnv, ctx: ExecutionContext) {
  const rid = uuid();
  try {
   const url = new URL(req.url);
   if (url.search) return fail();
   const match = /^\/v1\/downloads\/([a-f0-9-]{36})\/archive$/.exec(url.pathname);
   if (url.pathname !== "/v1/download-sessions" && !match) return fail("NOT_FOUND", 404, "Not found.");
   checkMethod(req, [match ? "GET" : "POST"]);
   if (env.DOWNLOAD_ENABLED !== "1") return unavailable();
   const ipKey = await hash(bytes(req.headers.get("CF-Connecting-IP") ?? "unknown"));
   await limit(env.DOWNLOAD_LIMIT, ipKey);
   if (match) return await sendArchive(req, env, ctx, id(match[1]), rid, ipKey);
   return await authority(env, "session", (await readBody(req, 2048)).data);
  } catch (err) {
   return errorResponse(err, rid);
  }
 },
 async scheduled(_event: ScheduledController, env: DownloadEnv) {
  const result = await authority(env, "cleanup", {});
  if (!result.ok) throw Error("Download cleanup failed");
  await result.body?.cancel();
 }
};
