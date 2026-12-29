import assert from 'node:assert/strict';
import {createPrivateKey, createPublicKey} from 'node:crypto';
import {readFileSync} from 'node:fs';
import {signPackage, fileDigest, verifyManifest} from '../server/apology-license/scripts/release-package.mjs';

const [command, version, zip, manifest, publicConfig, keyPath, timestamp] = process.argv.slice(2);
const {public_key: x, kid, audience: aud, test} = JSON.parse(readFileSync(publicConfig,'utf8'));
const publicKey = createPublicKey({key:{kty:'OKP',crv:'Ed25519',x},format:'jwk'});
assert.equal(test, false);
assert.equal(aud, 'apology.release.prod');
assert.match(version, /^(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})$/);

if (command === 'sign') {
  const key = createPrivateKey(readFileSync(keyPath));
  assert.ok(publicKey.equals(createPublicKey(key)), 'Wrong release key');
  const createdAt = Number(timestamp);
  assert.ok(Number.isSafeInteger(createdAt) && createdAt > 0);
  await signPackage({version,archive:zip,output:manifest,key,kid,aud,test,createdAt});
} else assert.equal(command, 'verify');

const release = verifyManifest(readFileSync(manifest, 'utf8').trim(),publicKey,kid,aud,false);
assert.equal(release.version,version);
assert.equal(release.sha256,await fileDigest(zip));
console.log(`${release.version} ${release.bytes} ${release.sha256}`);
