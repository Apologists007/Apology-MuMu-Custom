import assert from 'node:assert/strict';
import {execFileSync} from 'node:child_process';
import {createPrivateKey, createPublicKey, verify} from 'node:crypto';
import {lstat, mkdir, readFile, stat} from 'node:fs/promises';
import {join, resolve, sep} from 'node:path';
import {fileDigest, signPackage} from '../server/apology-license/scripts/release-package.mjs';
import {catalogName, prepareComponents, trust} from './components.mjs';

const [previous, next, output, publicConfig, keyFile] = process.argv.slice(2).map(value => resolve(value));
if (!keyFile) throw Error('Usage: node installer/prepare-ota.mjs OLD_STAGE NEW_STAGE NEW_OUTPUT DELIVERY_PUBLIC PRIVATE_PEM');
if (await stat(join(next,catalogName)).then(()=>true,error=>{
    if(error.code==='ENOENT') return false;
    throw error;
})) {
    console.log(JSON.stringify(await prepareComponents(previous,next,output,await trust(publicConfig,keyFile,output)),null,2));
} else {
const repository = resolve(import.meta.dirname, '..');
for (const directory of [repository, output, previous, next])
    assert.ok(!keyFile.toLowerCase().startsWith(directory.toLowerCase() + sep), 'Keep the private key outside sources and artifacts');

const {public_key: x, kid, audience: aud, test} = JSON.parse(await readFile(publicConfig, 'utf8'));
assert.equal(test, false);
assert.equal(aud, 'apology.release.prod');
const publicKey = createPublicKey({key: {kty: 'OKP', crv: 'Ed25519', x}, format: 'jwk'});
const key = createPrivateKey(await readFile(keyFile));
assert.ok(publicKey.equals(createPublicKey(key)), 'Wrong release signing key');

const {client: inventory} = JSON.parse(await readFile(new URL('../release/network-files.json', import.meta.url), 'utf8'));
const mutable = new Set(['generic/ApologyPlugin.dll', 'generic/ApologyCapture.exe',
    'ApologyVulkan/ReShade64.dll', 'ApologyVulkan/ReShade64.json']);

async function signedStage(directory) {
    const envelope = await readFile(join(directory, 'Apology.release'));
    assert.ok(envelope.length > 64 && envelope.length <= 65536 &&
        verify(null, envelope.subarray(64), publicKey, envelope.subarray(0, 64)), 'Invalid client manifest signature');
    const {schema, version, files} = JSON.parse(envelope.subarray(64));
    assert.equal(schema, 'Apology.Windows.Release/1');
    assert.match(version, /^(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})$/);
    assert.deepEqual(files.map(file => file.path), inventory, 'An OTA-enabled full release is required');
    for (const {root, path, bytes, sha256} of files) {
        assert.equal(root, 'client');
        assert.match(sha256, /^[a-f0-9]{64}$/);
        assert.ok(Number.isSafeInteger(bytes) && bytes >= 0);
        if (bytes || mutable.has(path) || path === 'ApologyLauncher.exe' || path === 'ApologyUpdater.exe') {
            const filename = join(directory, path);
            const info = await lstat(filename);
            assert.ok(info.isFile() && bytes > 0 && info.size === bytes, 'Invalid size or file type: ' + path);
            assert.equal(Buffer.from(await fileDigest(filename), 'base64url').toString('hex'), sha256, path);
        }
    }
    return {version, files};
}

async function defaultsDigest(directory) {
    const filename = join(directory, 'ApologyDefaults.inventory.json');
    try { return await fileDigest(filename); }
    catch (error) { if (error.code === 'ENOENT') return null; throw error; }
}

assert.equal(await defaultsDigest(previous), await defaultsDigest(next),
    'A full release is required to add or change the factory defaults');

const before = await signedStage(previous);
const after = await signedStage(next);
const oldParts = before.version.split('.').map(Number);
const newParts = after.version.split('.').map(Number);
const firstDifference = newParts.findIndex((value, index) => value !== oldParts[index]);
assert.ok(firstDifference >= 0 && newParts[firstDifference] > oldParts[firstDifference], 'Target version must be newer');

const changed = after.files.filter((file, index) => {
    const old = before.files[index];
    return file.sha256 !== old.sha256 || file.bytes !== old.bytes;
}).map(file => file.path);
for (const file of changed)
    assert.ok(mutable.has(file), 'A full release is required to change ' + file);

await mkdir(output);
const version = after.version + '-ota.' + before.version;
const archive = join(output, 'Apology-' + version + '.zip');
execFileSync('tar.exe', ['--format', 'zip', '--options', 'zip:compression=deflate', '-cf', archive,
    '-C', next, ...changed, 'Apology.release'], {stdio: 'inherit'});
assert.ok((await stat(archive)).size <= 128 * 1024 * 1024, 'OTA package exceeds the client size limit');
const {payload} = await signPackage({version, archive, output: join(output, 'manifest.jws'), key, kid, aud});
console.log(JSON.stringify({archive, files: changed, ...payload}, null, 2));
}
