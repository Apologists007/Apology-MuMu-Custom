import {bytes, checkMethod, db, exact, fail, first, hash, id, int, limit, now, q, readBody, response, str, unb64, uuid, type DB, type Env} from "./common";
import {importDevice, splitJws} from "./crypto";

const day = 86400;
const retention = 7 * day;
const historyRetention = 30 * day;
const maximum = 64 * 1024;
const unavailable = () => fail("DIAGNOSTICS_UNAVAILABLE",404,"Diagnostic request unavailable.");
const conflict = () => fail("DIAGNOSTICS_CONFLICT",409,"Diagnostic request changed.");
const online = () => fail("ONLINE_ACTIVATION_REQUIRED",403,"Fresh Windows activation required.");
const choice = (value: unknown, allowed: string[]) => str(value, new RegExp("^(?:" + allowed.join("|") + ")$"));
export const diagnosticsEnabled = (e: Env) => e.DIAGNOSTICS_ENABLED === "1" && !!e.DIAGNOSTIC_REPORTS;

function report(value: unknown) {
 const data = exact(value, ["schema","version","installation","guest","phases"]);
 str(data.schema, /^apology-diagnostics\/1$/);
 str(data.version, /^(?:[0-9]{1,8}\.[0-9]{1,8}(?:\.[0-9]{1,8})?(?:-local)?|unknown)$/);
 choice(data.installation, ["ready","warning","missing","unknown"]);
 choice(data.guest, ["connected","unavailable","unknown"]);
 if (!Array.isArray(data.phases) || data.phases.length > 2) return fail();
 const seen = new Set<string>();
 for (const item of data.phases) {
  const phase = exact(item, ["app","held","guest_down","dispatch_touch","qt_down","qt_up","guest_access","viewport","overlay"]);
  const app = choice(phase.app, ["training","play_store_or_settings"]);
  if (seen.has(app)) return fail();
  seen.add(app);
  for (const name of ["held","guest_down","dispatch_touch","qt_down","qt_up"])
   if (phase[name] !== null) int(phase[name], 0, 1024);
  choice(phase.guest_access, ["ok","permission_limited","unavailable"]);
  choice(phase.viewport, ["inside","outside","unknown"]);
  choice(phase.overlay, ["active","clear","unknown"]);
 }
 return data;
}

type Row = {id:string; state:string; created_at:number; expires_at:number; uploaded_at:number|null; report_key:string|null; report_digest:string|null};
const activationQuery = `SELECT a.activation_id,c.device_key,c.decision FROM windows_download_entitlements a
 JOIN challenges c ON c.result_activation=a.activation_id AND c.license_id=a.license_id
 JOIN signing_policy p ON p.id=1 AND p.generation=c.result_generation AND p.kid=c.result_kid
 WHERE c.id=? AND c.product='apology.windows' AND c.proof_hash IS NOT NULL AND c.expires_at>unixepoch()
 AND a.min_build<=c.build AND a.seq=c.result_seq
 AND c.snapshot=json_array(a.license_revision,a.customer_revision,a.epoch,a.policy_revision,a.activation_revision,a.seq,p.generation,p.kid)`;

export async function clientDiagnostics(req: Request, e: Env, operation: string, rid: string) {
 if (!diagnosticsEnabled(e)) return unavailable();
 checkMethod(req, ["POST"]);
 const o = exact((await readBody(req, maximum)).data, ["challenge_id","request_id","proof","report"]);
 const action = choice(operation, ["pending","accept","decline","upload"]);
 const challenge = id(o.challenge_id);
 const request = action === "pending" && o.request_id === null ? "-" : id(o.request_id);
 if ((action === "pending") !== (request === "-") || (action !== "upload" && o.report !== null)) return fail();
 const d = db(e);
 const identity = await first<{activation_id:string; device_key:string; decision:string}>(d, activationQuery, challenge);
 if (!identity) return online();
 const decision = splitJws(identity.decision).payload as {decision:string; offline_until:number};
 if (decision.decision !== "allow" || decision.offline_until <= now()) return online();
 const body = action === "upload" ? JSON.stringify(report(o.report)) : "";
 const digest = body ? await hash(bytes(body)) : "-";
 const binding = ["APOLOGY-DIAGNOSTICS-V1",e.AUD,challenge,action,request,digest].join("\n");
 if (!await crypto.subtle.verify({name:"ECDSA",hash:"SHA-256"},await importDevice(identity.device_key),unb64(o.proof,64),bytes(binding)))
  return fail("INVALID_PROOF",403,"Invalid device proof.");
 const activation = identity.activation_id;
 await limit(e.DEVICE_LIMIT,"diagnostics:"+activation);
 if (action === "pending") {
  const result = await first<Row>(d,`SELECT id,state,expires_at FROM diagnostic_requests WHERE activation_id=?
   AND state IN ('pending','accepted') AND expires_at>unixepoch() ORDER BY created_at LIMIT 1`,activation);
  return response({request:result},200,rid);
 }
 const load = () => first<Row>(d,"SELECT * FROM diagnostic_requests WHERE id=? AND activation_id=?",request,activation);
 const row = await load();
 if (!row || row.expires_at <= now()) return unavailable();
 if (action === "accept" || action === "decline") {
  const state = action === "accept" ? "accepted" : "declined";
  if (row.state === state) return response({state},200,rid);
  const updated = await q(d,`UPDATE diagnostic_requests SET state=? WHERE id=? AND activation_id=? AND expires_at>unixepoch()
   AND (state='pending' OR (state='accepted' AND ?='declined')) AND EXISTS(${activationQuery})`,
   state,request,activation,state,challenge).run();
  if (!updated.meta.changes && (await load())?.state !== state) return conflict();
  return response({state},200,rid);
 }
 if (row.state === "uploaded" && row.report_digest === digest) return response({state:"uploaded"},200,rid);
 if (row.state !== "accepted") return conflict();
 const bucket = e.DIAGNOSTIC_REPORTS!;
 const key = "reports/" + uuid() + ".json";
 await bucket.put(key,body,{httpMetadata:{contentType:"application/json"}});
 let keep = false;
 try {
  const updated = await q(d,`UPDATE diagnostic_requests SET state='uploaded',uploaded_at=unixepoch(),report_key=?,report_digest=?
   WHERE id=? AND activation_id=? AND state='accepted' AND expires_at>unixepoch() AND EXISTS(${activationQuery})`,
   key,digest,request,activation,challenge).run();
  keep = updated.meta.changes === 1;
  if (!keep && (await load())?.report_digest !== digest) return conflict();
  return response({state:"uploaded"},200,rid);
 } catch (error) {
  // Resolve an ambiguous D1 write before removing its associated object.
  try { keep = (await load())?.report_key === key; } catch { keep = true; }
  throw error;
 } finally { if (!keep) await bucket.delete(key); }
}

export async function createDiagnostic(d: DB, activation: string, request: string) {
 const t = now();
 if (!await first(d,"SELECT activation_id FROM windows_download_entitlements WHERE activation_id=?",activation)) return unavailable();
 if (await first(d,`SELECT id FROM diagnostic_requests WHERE activation_id=? AND state IN ('pending','accepted') AND expires_at>?`,activation,t))
  return conflict();
 return {record:{id:request,state:"pending",expires_at:t+day},
  statement:q(d,"INSERT INTO diagnostic_requests(id,activation_id,state,created_at,expires_at) VALUES(?,?,'pending',?,?)",request,activation,t,t+day)};
}

export async function getDiagnostic(d: DB, e: Env, request: string, rid: string) {
 if (!diagnosticsEnabled(e)) return unavailable();
 const row = await first<Row>(d,"SELECT * FROM diagnostic_requests WHERE id=?",request);
 if (!row) return unavailable();
 const {id:diagnosticId,state,expires_at,uploaded_at} = row;
 if (state !== "uploaded" || !row.report_key || !row.uploaded_at || row.uploaded_at + retention <= now())
  return response({id:diagnosticId,state:state !== "uploaded" && expires_at <= now() ? "expired" : state,expires_at,report:null},200,rid);
 const file = await e.DIAGNOSTIC_REPORTS!.get(row.report_key);
 if (!file || file.size > maximum) return unavailable();
 const content = await file.text();
 if (await hash(bytes(content)) !== row.report_digest) return unavailable();
 return response({id:diagnosticId,state,expires_at,uploaded_at,report:report(JSON.parse(content))},200,rid);
}

export async function diagnosticHistory(d: DB, e: Env, activation: string, url: URL, rid: string) {
 if (!diagnosticsEnabled(e)) return unavailable();
 const params = url.searchParams;
 for (const key of params.keys()) if (key !== "cursor" || params.getAll(key).length !== 1) return fail();
 const cursor = params.get("cursor");
 const boundary = cursor === null ? null : str(cursor,/^\d{1,10}:[0-9a-f-]{36}$/).split(":");
 if (boundary) id(boundary[1]);
 const result = await q(d,`SELECT id,state,created_at,expires_at,uploaded_at,report_key
  FROM diagnostic_requests WHERE activation_id=? AND created_at>?
  AND (? IS NULL OR (created_at,id)<(?,?))
  ORDER BY created_at DESC,id DESC LIMIT 21`,activation,now()-historyRetention,
  boundary?.[0] ?? null,boundary ? Number(boundary[0]) : 0,boundary?.[1] ?? "").all<Row>();
 const items = result.results.slice(0,20).map(row => ({
  id:row.id,created_at:row.created_at,expires_at:row.expires_at,uploaded_at:row.uploaded_at,
  state:["pending","accepted"].includes(row.state) && row.expires_at<=now() ? "expired" : row.state,
  has_report:!!row.report_key && row.uploaded_at !== null && row.uploaded_at + retention > now()
 }));
 const last = items.at(-1);
 return response({items,next_cursor:result.results.length>20 && last ? last.created_at+":"+last.id : null},200,rid);
}

export async function latestDiagnostic(d: DB, e: Env, activation: string, rid: string) {
 if (!diagnosticsEnabled(e)) return unavailable();
 const row = await first<Pick<Row,"id">>(d,
  "SELECT id FROM diagnostic_requests WHERE activation_id=? ORDER BY created_at DESC, rowid DESC LIMIT 1",activation);
 return row ? getDiagnostic(d,e,row.id,rid) : response({id:null,state:"none",report:null},200,rid);
}

export async function expireDiagnostics(e: Env) {
 if (!e.DIAGNOSTIC_REPORTS) return;
 const d = db(e);
 const expired = await q(d,`SELECT id,report_key FROM diagnostic_requests
  WHERE report_key IS NOT NULL AND uploaded_at<=? LIMIT 100`,now()-retention).all<Pick<Row,"id"|"report_key">>();
 for (const row of expired.results) {
  if (row.report_key) await e.DIAGNOSTIC_REPORTS.delete(row.report_key);
  await q(d,"UPDATE diagnostic_requests SET report_key=NULL,report_digest=NULL WHERE id=?",row.id).run();
 }
 await q(d,`DELETE FROM diagnostic_requests WHERE id IN
  (SELECT id FROM diagnostic_requests WHERE created_at<=? AND report_key IS NULL LIMIT 100)`,now()-historyRetention).run();
}
