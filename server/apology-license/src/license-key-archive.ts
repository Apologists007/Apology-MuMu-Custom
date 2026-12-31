import { b64, bytes, licenseKey, unb64, unavailable, utf8, type Env } from "./common";

async function archiveKey(e: Env) {
    if (!e.LICENSE_KEY_ARCHIVE_SECRET) return unavailable();
    return crypto.subtle.importKey("raw", unb64(e.LICENSE_KEY_ARCHIVE_SECRET, 32), "AES-GCM", false, ["encrypt", "decrypt"]);
}

function context(e: Env, licenseId: string, digest: string) {
    return bytes(JSON.stringify(["apology-license-key-v1", e.AUD, licenseId, digest]));
}

export async function archiveLicenseKey(e: Env, licenseId: string, digest: string, value: string) {
    const iv = crypto.getRandomValues(new Uint8Array(12));
    const encrypted = await crypto.subtle.encrypt(
        { name: "AES-GCM", iv, additionalData: context(e, licenseId, digest) }, await archiveKey(e), bytes(value)
    );
    return `${b64(iv)}.${b64(new Uint8Array(encrypted))}`;
}

export async function openLicenseKey(e: Env, licenseId: string, digest: string, value: string) {
    try {
        const [iv, encrypted] = value.split(".");
        const clear = await crypto.subtle.decrypt(
            { name: "AES-GCM", iv: unb64(iv, 12), additionalData: context(e, licenseId, digest) },
            await archiveKey(e), unb64(encrypted, 52)
        );
        return licenseKey(utf8(new Uint8Array(clear)));
    } catch {
        return unavailable();
    }
}
