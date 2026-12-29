import { createHash, createPrivateKey, createPublicKey, randomBytes, sign, verify } from "node:crypto";
import { createReadStream } from "node:fs";
import { mkdtemp, mkdir, readFile, rm, stat, writeFile } from "node:fs/promises";
import { tmpdir } from "node:os";
import { join, resolve } from "node:path";
import { execFileSync } from "node:child_process";
import { pathToFileURL } from "node:url";

const encoding = value => Buffer.from(JSON.stringify(value)).toString("base64url");
export async function fileDigest(path) {
 const digest = createHash("sha256");
 for await (const chunk of createReadStream(path)) digest.update(chunk);
 return digest.digest("base64url");
}

export function verifyManifest(token, key, kid, aud, testOnly = true) {
 const [header, body, sig, extra] = token.split(".");
 if (!header || !body || !sig || extra !== undefined) throw Error("Invalid compact manifest");
 const h = JSON.parse(Buffer.from(header, "base64url"));
 if (key.asymmetricKeyType !== "ed25519" || h.alg !== "Ed25519" || h.typ !== "apology-release-v1" || h.kid !== kid
     || !verify(null, Buffer.from(header+"."+body), key, Buffer.from(sig,"base64url"))) throw Error("Invalid manifest signature");
 const manifest = JSON.parse(Buffer.from(body, "base64url"));
 if (manifest.v !== 1 || manifest.aud !== aud || manifest.product !== "apology.windows"
     || !/^[0-9]{1,8}\.[0-9]{1,8}\.[0-9]{1,8}(?:-[a-z0-9][a-z0-9.-]{0,31})?$/.test(manifest.version)
     || !Number.isSafeInteger(manifest.bytes) || manifest.bytes<1 || manifest.bytes>4_000_000_000
     || !/^[A-Za-z0-9_-]{43}$/.test(manifest.sha256) || manifest.test !== testOnly) throw Error("Invalid release manifest");
 return manifest;
}

export async function signPackage({version, archive, output, key, kid, aud, test = false, createdAt}) {
 const payload = {v:1,aud,product:"apology.windows",version,bytes:(await stat(archive)).size,
  sha256:await fileDigest(archive),created_at:createdAt ?? Math.floor(Date.now()/1000),test};
 const input = encoding({alg:"Ed25519",typ:"apology-release-v1",kid})+"."+encoding(payload);
 const signed = input+"."+sign(null,Buffer.from(input),key).toString("base64url");
 verifyManifest(signed,createPublicKey(key),kid,aud,test);
 await writeFile(output,signed+"\n",{flag:"wx"});
 return {archive,signed,payload};
}

export async function packFixture({version, output, key, kid, aud}) {
 if (!/^[0-9]{1,8}\.[0-9]{1,8}\.[0-9]{1,8}-test(?:[.-][a-z0-9][a-z0-9.-]{0,25})?$/.test(version)
     || !/^[a-z0-9_-]{1,32}$/.test(kid) || !/^apology\.release\.(test|staging|prod)$/.test(aud)
     || key.asymmetricKeyType !== "ed25519") throw Error("Invalid test version, key, kid or audience");
 const stage = await mkdtemp(join(tmpdir(),"apology-release-fixture-"));
 const dir = resolve(output);
 try {
  // Archive contents are generated here from scratch.
  await mkdir(dir, {recursive: false});
  const archive = join(dir, `Apology-${version}.zip`);
  await writeFile(join(stage,"README.txt"),"Apology synthetic download fixture. Installable components are absent.\n");
  await writeFile(join(stage,"payload.bin"),randomBytes(8*1024*1024));
  execFileSync(process.platform === "win32" ? "tar.exe" : "bsdtar", ["-a","-cf",archive,"-C",stage,"README.txt","payload.bin"]);
  return await signPackage({version,archive,output:join(dir,"manifest.jws"),key,kid,aud,test:true});
 } finally {
  await rm(stage,{recursive:true,force:true});
 }
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
 const [, , command, path, arg, keyPath, kid, aud] = process.argv;
 if (command==="pack") {
  await packFixture({version:path,output:arg,key:createPrivateKey(await readFile(keyPath)),kid,aud});
 } else if (command==="verify") {
  const manifest=verifyManifest((await readFile(path,"utf8")).trim(),createPublicKey(await readFile(keyPath)),kid,aud);
  if ((await stat(arg)).size!==manifest.bytes || await fileDigest(arg)!==manifest.sha256) throw Error("Archive integrity check failed");
  console.log("Manifest signature and archive SHA-256 verified");
 } else {
  throw Error("Usage: release-package.mjs pack VERSION NEW_DIR PRIVATE_PEM KID AUD | verify MANIFEST ARCHIVE PUBLIC_PEM KID AUD");
 }
}
