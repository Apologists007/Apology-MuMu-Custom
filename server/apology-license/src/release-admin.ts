import { exact, fail, first, id, int, invalid, now, q, str, uuid, type DB, type Env, type Obj } from "./common";
import { manifest, storageCap, type Release } from "./release-common";
import type { Mutation } from "./admin-api";

type Control = { enabled: number; revision: number };
const conflict = (message = "Resource has changed.") => fail("CONFLICT", 409, message);
const missing = () => fail("NOT_FOUND", 404, "Release not found.");
export const releaseRecord = async (d: DB, i: string) =>
 (await first<Release>(d, "SELECT * FROM releases WHERE id=?", id(i))) ?? missing();
export const releaseControl = async (d: DB) =>
 (await first<Control>(d, "SELECT enabled,revision FROM release_control WHERE id=1"))!;
export const reserved = async (d: DB) =>
 (await first<{bytes: number}>(d, "SELECT coalesce(sum(bytes),0) bytes FROM releases WHERE state<>'purged'"))!.bytes;
export function releaseView(r: Release) {
 return {id: r.id, version: r.version, bytes: r.bytes, sha256: r.sha256, uploaded: r.etag !== null,
  state: r.state, published_at: r.published_at, revision: r.revision, pilot_license_id: r.pilot_license_id};
}

export async function prepareRelease(d: DB, env: Env, method: string, parts: string[], o: Obj): Promise<Mutation> {
 const [, i, action] = parts;
 const base = {status: 200, secret: false, before: null, after: null};
 if (i === "control") {
  exact(o, ["enabled", "expected_revision"]);
  if (typeof o.enabled !== "boolean") return invalid();
  const old = await releaseControl(d);
  if (old.revision !== int(o.expected_revision)) return conflict();
  const result = {enabled: Number(o.enabled), revision: old.revision+1};
  return {...base, action: "release.control", scope: "release-control", result, before: old, after: result,
   statements: [q(d, "UPDATE release_control SET enabled=?,revision=? WHERE id=1", result.enabled, result.revision)]};
 }
 if (method === "POST") {
  const scoped = Object.hasOwn(o, "pilot_license_id");
  exact(o, scoped ? ["manifest", "pilot_license_id"] : ["manifest"]);
  const pilot = scoped ? id(o.pilot_license_id) : null;
  const m = await manifest(o.manifest, env);
  if ((!m.test && pilot === null && env.RELEASE_TEST_ONLY !== "0") || m.created_at>now()+60) return invalid();
  if (pilot && !await first(d, "SELECT license_id FROM grants WHERE license_id=? AND product='apology.windows'", pilot)) return invalid();
  if (await reserved(d)+m.bytes>storageCap) return conflict("Storage budget exceeded.");
  const release: Release = {id: uuid(), version: m.version, bytes: m.bytes, sha256: m.sha256,
   manifest: m.signed, etag: null, state: "draft", published_at: null, revision: 1, pilot_license_id: pilot};
  const result = releaseView(release);
  return {...base, status: 201, action: "release.reserve", scope: release.id, result, after: result,
   statements: [q(d, `INSERT INTO releases(id,version,bytes,sha256,manifest,state,revision,pilot_license_id)
    VALUES(?,?,?,?,?,'draft',1,?)`, release.id, release.version, release.bytes, release.sha256, release.manifest, pilot)]};
 }
 const old = await releaseRecord(d, i);
 const oldView = releaseView(old);
 if (int(o.expected_revision) !== old.revision) return conflict();
 if (action === "promote") {
  exact(o, ["expected_revision"]);
  if (env.RELEASE_TEST_ONLY !== "0" || old.state !== "published" || old.etag === null || old.pilot_license_id === null)
   return conflict("Release is not eligible for commercial distribution.");
  const signed = await manifest(old.manifest, env);
  if (signed.test || signed.version !== old.version || signed.bytes !== old.bytes || signed.sha256 !== old.sha256)
   return conflict("Commercial manifest does not match the sealed release.");
  const result = releaseView({...old, pilot_license_id: null, revision: old.revision+1});
  return {...base, action: "release.promote", scope: old.id, result, before: oldView, after: result,
   statements: [q(d, "UPDATE releases SET pilot_license_id=NULL,revision=? WHERE id=?", result.revision, old.id)]};
 }
 let next = {...old, revision: old.revision+1};
 if (action === "seal") {
  exact(o, ["expected_revision", "etag"]);
  if (old.state !== "draft" || old.etag !== null) return conflict();
  next.etag = str(o.etag, /^[a-f0-9]{32}(?:-(?:[1-9][0-9]{0,3}|10000))?$/);
 } else {
  exact(o, ["expected_revision", "state"]);
  const transitions: Record<string, string[]> = {
   draft: ["published", "retired"], published: ["paused", "retired"],
   paused: ["published", "retired"], retired: ["purged"], purged: []
  };
  const state = str(o.state, /^(published|paused|retired|purged)$/);
  if (!transitions[old.state].includes(state) || (state === "published" && old.etag === null)) return conflict("Release transition denied.");
  next.state = state;
  if (state === "published") next.published_at ??= now();
 }
 const result = releaseView(next);
 return {...base, action: action === "seal" ? "release.seal" : "release.state", scope: old.id,
  result, before: oldView, after: result, statements: [
   q(d, "UPDATE releases SET etag=?,state=?,published_at=?,revision=? WHERE id=?",
    next.etag, next.state, next.published_at, next.revision, old.id)
  ]};
}
