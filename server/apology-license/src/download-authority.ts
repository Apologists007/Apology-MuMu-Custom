import { WorkerEntrypoint } from "cloudflare:workers";
import { bytes, db, errorResponse, exact, fail, first, id, now, q, readBody, response, time, unb64, uuid, type DB, type Env } from "./common";
import { importDevice, splitJws } from "./crypto";
import { chunkCap, objectKey, readDaily, readWindowBytes, readWindowRequests, readWindowSeconds, releaseVersion, sessionDaily, type Release } from "./release-common";

type Online = {
 device_key: string; decision: string; license_id: string; activation_id: string;
 build: number; result_seq: number; snapshot: string;
};
type Session = { device_key: string; bytes: number };
const onlineRequired = () => fail("ONLINE_ACTIVATION_REQUIRED", 403, "Fresh online activation required.");
const denied = () => fail("DOWNLOAD_DENIED", 403, "Download session or license is unavailable.");
const replay = () => fail("REPLAY", 409, "Request already used.");
const throttled = (seconds = 60) => fail("DOWNLOAD_LIMIT", 429, "Download limit reached.", {}, {"Retry-After": String(seconds)});
const disabled = () => fail("DOWNLOADS_DISABLED", 503, "Downloads are paused.", {}, {"Retry-After": "60"});
const notFound = () => fail("RELEASE_UNAVAILABLE", 404, "Release unavailable.");
const releaseAccess = (license: string) => `(r.pilot_license_id=${license} OR (r.pilot_license_id IS NULL AND k.enabled=1))`;

async function prove(key: string, signature: unknown, transcript: (string | number)[]) {
 const valid = await crypto.subtle.verify({name: "ECDSA", hash: "SHA-256"}, await importDevice(key),
  unb64(signature, 64), bytes(transcript.join("\n")));
 if (!valid) fail("INVALID_PROOF", 403, "Invalid device proof.");
}

async function openSession(req: Request, e: Env, d: DB, rid: string) {
 const o = exact((await readBody(req, 2048)).data, ["challenge_id", "version", "proof"]);
 const challenge = id(o.challenge_id), version = o.version === null ? null : releaseVersion(o.version);
 const online = await first<Online>(d, `SELECT c.device_key,c.decision,c.license_id,c.result_activation activation_id,c.build,c.result_seq,c.snapshot
  FROM challenges c JOIN signing_policy p ON p.id=1 AND p.generation=c.result_generation AND p.kid=c.result_kid
  WHERE c.id=? AND c.product='apology.windows' AND c.proof_hash IS NOT NULL AND c.expires_at>unixepoch()`, challenge);
 if (!online?.decision) return onlineRequired();
 const decision = splitJws(online.decision).payload as {decision: string; offline_until: number};
 if (decision.decision !== "allow" || decision.offline_until <= now()) return onlineRequired();
 const control = await first<{enabled: number}>(d, "SELECT enabled FROM release_control WHERE id=1");
 const base = version && /^[0-9]{1,8}\.[0-9]{1,8}\.[0-9]{1,8}-ota$/.test(version) ? version.slice(0, -4) : null;
 const parts = base?.split(".").map(Number) ?? [0,0,0];
 const release = await first<Release>(d, `WITH eligible AS (
  SELECT r.*, CAST(r.version AS INTEGER) AS major, substr(r.version,instr(r.version,'.')+1) AS rest
  FROM releases r JOIN release_control k ON k.id=1
  WHERE r.state='published' AND ${releaseAccess("?")} AND (
   (? IS NULL AND instr(r.version,'-ota.')=0 AND r.version NOT GLOB '*-repair') OR r.version=? OR
   (?='0.0.0-full2' AND instr(r.version,'-')=0) OR
   (? IS NOT NULL AND r.version GLOB ('[0-9]*-ota.' || ?))
  )
 ), numbered AS (
  SELECT *, CAST(rest AS INTEGER) AS minor, CAST(substr(rest,instr(rest,'.')+1) AS INTEGER) AS patch
  FROM eligible
 )
 SELECT * FROM numbered WHERE
   (? IS NOT NULL OR (major,minor,patch)<(102,0,6)) AND
   (? IS NULL OR (major,minor,patch)>(?,?,?))
 ORDER BY (CASE WHEN ? IS NULL THEN published_at ELSE 0 END) DESC,
   major DESC,minor DESC,patch DESC,published_at DESC,id DESC LIMIT 1`,
  online.license_id, version, version, version, base, base, version, base, ...parts, version);
 if (!release && !control?.enabled) return disabled();
 await prove(online.device_key, o.proof, ["APOLOGY-DOWNLOAD-SESSION-V1", e.AUD, challenge, version ?? "-"]);
 if (!release) return notFound();
 const expires = Math.min(now()+900, decision.offline_until);
 const result = await q(d, `INSERT INTO download_sessions
  SELECT ?,a.license_id,a.activation_id,r.id,?,a.epoch,a.license_revision,a.customer_revision,r.revision,k.revision,unixepoch(),min(?,coalesce(a.expires_at,?))
  FROM windows_download_entitlements a JOIN releases r ON r.id=? AND r.state='published'
  JOIN release_control k ON k.id=1 AND ${releaseAccess("a.license_id")}
  JOIN challenges c ON c.id=? AND c.expires_at>unixepoch()
  JOIN signing_policy p ON p.id=1 AND p.generation=c.result_generation AND p.kid=c.result_kid
  WHERE a.activation_id=? AND a.license_id=? AND a.min_build<=? AND a.seq=?
  AND c.snapshot=json_array(a.license_revision,a.customer_revision,a.epoch,a.policy_revision,a.activation_revision,a.seq,p.generation,p.kid)
  AND (SELECT count(*) FROM download_sessions WHERE license_id=a.license_id AND created_at>unixepoch()-60)<4
  AND coalesce((SELECT sessions FROM download_usage WHERE day=unixepoch()/86400),0)<?
  ON CONFLICT(id) DO NOTHING RETURNING expires_at`,
  challenge, online.build, expires, expires, release.id, challenge, online.activation_id, online.license_id, online.build, online.result_seq, sessionDaily).first<{expires_at: number}>();
 if (!result) {
  if (await first(d, "SELECT id FROM download_sessions WHERE id=?", challenge)) return replay();
  if (!await first(d, "SELECT activation_id FROM windows_download_entitlements WHERE activation_id=?", online.activation_id)) return onlineRequired();
  const fresh = await first(d, `SELECT a.activation_id FROM windows_download_entitlements a
    JOIN challenges c ON c.id=? AND c.expires_at>unixepoch()
    JOIN signing_policy p ON p.id=1 AND p.generation=c.result_generation AND p.kid=c.result_kid
    WHERE a.activation_id=? AND a.min_build<=? AND a.seq=?
    AND c.snapshot=json_array(a.license_revision,a.customer_revision,a.epoch,a.policy_revision,a.activation_revision,a.seq,p.generation,p.kid)`,
   challenge, online.activation_id, online.build, online.result_seq);
  if (!fresh) return onlineRequired();
  return throttled();
 }
 return response({session_id: challenge, expires_at: result.expires_at, version: release.version, manifest: release.manifest, max_range_bytes: chunkCap}, 201, rid);
}

function rangeOf(range: string, size: number) {
 const reject = () => fail("RANGE_NOT_SATISFIABLE", 416, "Request one bounded byte range.", {}, {"Content-Range": `bytes */${size}`});
 if (range === "-") {
  if (size > chunkCap) return reject();
  return {offset: 0, length: size};
 }
 const m = /^bytes=(\d{0,10})-(\d{0,10})$/.exec(range);
 if (!m || (!m[1] && !m[2])) return reject();
 const offset = m[1] ? Number(m[1]) : Math.max(size - Number(m[2]), 0);
 const end = m[1] && m[2] ? Math.min(Number(m[2]), size-1) : size-1;
 const length = end-offset+1;
 if (length < 1 || length > chunkCap) return reject();
 return {offset, length};
}

const liveSession = `FROM download_sessions s JOIN windows_download_entitlements a ON a.activation_id=s.activation_id
 JOIN releases r ON r.id=s.release_id AND r.state='published' AND r.revision=s.release_revision
 JOIN release_control k ON k.id=1 AND k.revision=s.control_revision AND ${releaseAccess("a.license_id")}
 WHERE s.id=? AND s.expires_at>unixepoch() AND a.min_build<=s.build AND a.epoch=s.epoch
 AND a.license_revision=s.license_revision AND a.customer_revision=s.customer_revision`;

async function authorize(req: Request, e: Env, d: DB, rid: string) {
 const o = exact((await readBody(req, 2048)).data, ["session_id", "request_id", "timestamp", "range", "proof"]);
 const sid = id(o.session_id), requestId = id(o.request_id), timestamp = time(o.timestamp);
 const range = typeof o.range === "string" && o.range.length <= 32 ? o.range : "";
 if (Math.abs(now()-timestamp)>60) return fail("STALE_REQUEST", 403, "Request timestamp is outside the allowed window.");
 const session = await first<Session>(d, `SELECT a.device_key,r.bytes ${liveSession}`, sid);
 if (!session) return denied();
 await prove(session.device_key, o.proof, ["APOLOGY-DOWNLOAD-GET-V1", e.AUD, sid, requestId, timestamp, range]);
 const {offset, length} = rangeOf(range, session.bytes);
 const ipKey = req.headers.get("X-Download-IP-Key");
 const event = await q(d, `INSERT INTO download_events(id,release_id,license_id,at,deadline,offset,bytes,ip_key)
  SELECT ?,r.id,s.license_id,unixepoch(),min(unixepoch()+120,s.expires_at,coalesce(a.expires_at,unixepoch()+120)),?,?,?
  ${liveSession}
  AND NOT EXISTS(SELECT 1 FROM download_events WHERE license_id=s.license_id AND ended_at IS NULL AND deadline>unixepoch())
  AND (SELECT count(*)<? AND coalesce(sum(bytes),0)+?<=?
    FROM download_events WHERE license_id=s.license_id AND at>unixepoch()-?)
  AND (SELECT coalesce(sum(bytes),0)+?<=?
    FROM download_events WHERE ip_key=? AND at>unixepoch()-?)
  AND coalesce((SELECT reads FROM download_usage WHERE day=unixepoch()/86400),0)<?
  ON CONFLICT(id) DO NOTHING RETURNING deadline`, requestId, offset, length, ipKey, sid,
  readWindowRequests, length, readWindowBytes, readWindowSeconds,
  length, readWindowBytes, ipKey, readWindowSeconds, readDaily).first<{deadline: number}>();
 if (!event) {
  if (await first(d, "SELECT id FROM download_events WHERE id=?", requestId)) return replay();
  const live = await first<{license_id: string}>(d, `SELECT s.license_id ${liveSession}`, sid);
  if (!live) return denied();
  // The newest event that puts either window over budget must expire before this range fits.
  const wait = await first<{seconds: number | null}>(d, `WITH recent AS (
   SELECT 1 AS scope, at, bytes FROM download_events WHERE license_id=? AND at>unixepoch()-?
   UNION ALL
   SELECT 2 AS scope, at, bytes FROM download_events WHERE ip_key=? AND at>unixepoch()-?
  ), budgets AS (
   SELECT scope, at, count(*) OVER newest AS requests, sum(bytes) OVER newest AS total
   FROM recent WINDOW newest AS (PARTITION BY scope ORDER BY at DESC)
  )
  SELECT max(at)+?-unixepoch() AS seconds FROM budgets WHERE (scope=1 AND requests>=?) OR total+?>?`,
   live.license_id, readWindowSeconds, ipKey, readWindowSeconds,
   readWindowSeconds, readWindowRequests, length, readWindowBytes);
  const maxWait = req.headers.get("X-Apology-Max-Retry-After") === String(readWindowSeconds) ? readWindowSeconds : 60;
  return throttled(Math.min(wait?.seconds ?? 60, maxWait));
 }
 // Release identity and object metadata are immutable after a draft has been sealed.
 const release = await first<Release>(d, "SELECT r.* FROM download_events e JOIN releases r ON r.id=e.release_id WHERE e.id=?", requestId);
 if (!release?.etag) return fail("SERVICE_UNAVAILABLE", 503, "Release object unavailable.");
 return response({key: objectKey(release.version, release.sha256), etag: release.etag, size: release.bytes,
  version: release.version, offset, length, deadline: event.deadline}, 200, rid);
}

async function finish(req: Request, d: DB, rid: string) {
 const o = exact((await readBody(req, 1024)).data, ["request_id","outcome"]);
 if (o.outcome !== "served" && o.outcome !== "interrupted" && o.outcome !== "storage_error")
  return fail();
 await q(d, "UPDATE download_events SET ended_at=unixepoch(),outcome=? WHERE id=? AND ended_at IS NULL", o.outcome, id(o.request_id)).run();
 return response({ok: true}, 200, rid);
}

// Only a service binding to this named entrypoint can call these handlers.
export class DownloadAuthority extends WorkerEntrypoint<Env> {
 async fetch(req: Request) {
  const rid = uuid();
  try {
   const path = new URL(req.url).pathname, d = db(this.env);
   if (req.method !== "POST") return fail("METHOD_NOT_ALLOWED", 405, "Method not allowed.");
   if (path === "/session") return await openSession(req, this.env, d, rid);
   if (path === "/authorize") return await authorize(req, this.env, d, rid);
   if (path === "/finish") return await finish(req, d, rid);
   if (path === "/cleanup") {
    await d.batch([
     q(d, "DELETE FROM download_sessions WHERE id IN (SELECT id FROM download_sessions WHERE expires_at<=unixepoch() ORDER BY expires_at LIMIT 100)"),
     q(d, "DELETE FROM download_events WHERE id IN (SELECT id FROM download_events WHERE at<unixepoch()-2592000 ORDER BY at LIMIT 100)"),
     q(d, "DELETE FROM download_usage WHERE day<unixepoch()/86400-90")
    ]);
    return response({ok: true}, 200, rid);
   }
   return fail("NOT_FOUND", 404, "Not found.");
  } catch (err) { return errorResponse(err, rid); }
 }
}
