import assert from 'node:assert/strict';
import { createPublicKey, verify } from 'node:crypto';
import { readFileSync, writeFileSync } from 'node:fs';

const [input, output] = process.argv.slice(2);
const { aud, license_origin: origin, root_kid: kid, root_public_key: root, keyset, ...extra } =
  JSON.parse(readFileSync(input, 'utf8'));

assert.ok(Object.keys(extra).length === 0, 'Expected the public client configuration only');
assert.equal(aud, 'apology.license.prod', 'Expected the production audience');
assert.match(origin, /^https:\/\/apology-license-prod\.[a-z0-9-]+\.workers\.dev$/);
assert.match(kid, /^root-prod-[a-z0-9-]+$/);
assert.match(root, /^[A-Za-z0-9_-]{43}$/);
assert.match(keyset, /^(?:[A-Za-z0-9_-]+\.){2}[A-Za-z0-9_-]{86}$/);

const [header, payload, signature] = keyset.split('.');
const decode = encoded => JSON.parse(Buffer.from(encoded, 'base64url'));
assert.deepEqual(decode(header), { alg: 'Ed25519', typ: 'apology-keyset-v1', kid });
const rootKey = createPublicKey({ key: { kty: 'OKP', crv: 'Ed25519', x: root }, format: 'jwk' });
assert.ok(verify(null, Buffer.from(header + '.' + payload), rootKey, Buffer.from(signature, 'base64url')),
  'Invalid production keyset signature');

const claims = decode(payload);
const now = Math.floor(Date.now() / 1000);
assert.equal(claims.aud, aud);
assert.ok(claims.v === 1 && claims.iat <= now && claims.exp > now, 'Production keyset is outside its validity period');
assert.ok(claims.keys.some(key => key.not_before <= now && key.not_after > now &&
    !claims.revoked_kids.includes(key.kid)), 'Production keyset has no usable lease key');

writeFileSync(output, [
  '#pragma once',
  '#include "apology/windows_build.h"',
  'inline constexpr char production_root_kid[] = "' + kid + '";',
  'inline constexpr char production_root_public_key[] = "' + root + '";',
  'inline constexpr char production_keyset[] = "' + keyset + '";',
  'inline constexpr wchar_t production_origin[] = L"' + origin + '";',
  '',
].join('\n'));
