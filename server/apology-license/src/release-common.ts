import { exact, int, invalid, kid, str, time, unb64, type Obj } from "./common";
import { verifyEd } from "./crypto";

export const storageCap = 8_000_000_000;
export const archiveCap = 4_000_000_000;
export const chunkCap = 32 * 1024 * 1024;
export const sessionDaily = 1000;
export const readDaily = 2000;
export const readWindowSeconds = 300;
export const readWindowBytes = 2_000_000_000;
export const readWindowRequests = 60;
export const releaseVersion = (value: unknown) => str(value, /^[0-9]{1,8}\.[0-9]{1,8}\.[0-9]{1,8}(?:-[a-z0-9][a-z0-9.-]{0,31})?$/);
export const objectKey = (version: string, sha256: string) => `releases/${version}/${sha256}.zip`;
export type Release = {
 id: string; version: string; bytes: number; sha256: string; manifest: string;
 etag: string | null; state: string; published_at: number | null; revision: number;
 pilot_license_id: string | null;
};
export type ReleaseTrust = { RELEASE_PUBLIC?: string; RELEASE_KID?: string; RELEASE_AUD?: string };
export async function manifest(token: unknown, trust: ReleaseTrust) {
 const signed = str(token, /^[A-Za-z0-9_.-]{1,4096}$/);
 const payload: Obj = exact(await verifyEd(signed, trust.RELEASE_PUBLIC ?? "", "apology-release-v1", kid(trust.RELEASE_KID)),
  ["v", "aud", "product", "version", "bytes", "sha256", "created_at", "test"]);
 if (payload.v !== 1 || !trust.RELEASE_AUD || payload.aud !== trust.RELEASE_AUD || payload.product !== "apology.windows"
     || typeof payload.test !== "boolean") return invalid();
 const version = releaseVersion(payload.version), bytes = int(payload.bytes, 1, archiveCap);
 unb64(payload.sha256, 32);
 return { signed, version, bytes, sha256: payload.sha256 as string, created_at: time(payload.created_at), test: payload.test };
}
