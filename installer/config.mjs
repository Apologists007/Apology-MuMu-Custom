import assert from 'node:assert/strict';
import {readFileSync, writeFileSync} from 'node:fs';
import {createPublicKey} from 'node:crypto';

const [input, output, innerPin] = process.argv.slice(2);
const {origin, kid, public_key: key, audience, test, ...extra} = JSON.parse(readFileSync(input, 'utf8'));
assert.deepEqual(extra, {});
assert.match(origin, /^https:\/\/apology-download-prod\.[a-z0-9-]+\.workers\.dev$/);
assert.match(kid, /^[a-z0-9][a-z0-9._-]{0,47}$/);
assert.match(key, /^[A-Za-z0-9_-]{43}$/);
assert.equal(Buffer.from(key, 'base64url').toString('base64url'), key);
createPublicKey({key: {kty: 'OKP', crv: 'Ed25519', x: key}, format: 'jwk'});
assert.equal(audience, 'apology.release.prod');
assert.equal(typeof test, 'boolean');
assert.equal(/(?:test|fixture|lab)/.test(kid), test, 'Use separate production and fixture release keys');

writeFileSync(output, `#pragma once
inline constexpr wchar_t delivery_host[] = L"${new URL(origin).hostname}";
inline constexpr char delivery_kid[] = "${kid}";
inline constexpr char delivery_public_key[] = "${key}";
inline constexpr char delivery_audience[] = "${audience}";
inline constexpr bool delivery_test = ${test};
`);
writeFileSync(innerPin, Buffer.from(key, 'base64url').toString('hex') + '\n');
