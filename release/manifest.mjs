import { createHash, createPrivateKey, createPublicKey, sign, verify } from 'node:crypto';
import { createReadStream, lstatSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve, dirname } from 'node:path';

const policy = JSON.parse(readFileSync(new URL('files.json', import.meta.url), 'utf8'));
const pin = readFileSync(new URL('release-public.hex', import.meta.url), 'utf8').trim();
if (!/^[0-9a-f]{64}$/.test(pin)) throw new Error('Invalid Ed25519 release pin');
const publicKey = createPublicKey({
    format: 'der', type: 'spki',
    key: Buffer.from('302a300506032b6570032100' + pin, 'hex'),
});
const inventory = Object.entries(policy).flatMap(([root, files]) => files.map(path => ({ root, path })));
const schema = 'Apology.Windows.Release/1';
const manifestName = 'Apology.release';
const versionPattern = /^[0-9]+(?:\.[0-9]+){0,3}(?:-[a-zA-Z0-9.-]+)?$/;
const maxManifestBytes = 65536;

function checkVersion(version) {
    if (typeof version !== 'string' || version.length > 48 || !versionPattern.test(version)) {
        throw new Error('Invalid release version');
    }
}

function plainItem(path, kind) {
    const stat = lstatSync(path);
    if (!(kind === 'directory' ? stat.isDirectory() : stat.isFile()) || stat.isSymbolicLink()) {
        throw new Error(`Expected a regular ${kind}: ${path}`);
    }
    return stat;
}

function checkDirectoryTree(path) {
    const parent = dirname(path);
    if (parent !== path) checkDirectoryTree(parent);
    plainItem(path, 'directory');
}

async function measure(root, path) {
    const file = join(root, path);
    checkDirectoryTree(dirname(file));
    const { size } = plainItem(file, 'file');
    const hash = createHash('sha256');
    let bytes = 0;
    for await (const chunk of createReadStream(file)) {
        hash.update(chunk);
        bytes += chunk.length;
    }
    if (bytes !== size || bytes === 0) throw new Error(`Incomplete file: ${file}`);
    return { bytes, sha256: hash.digest('hex') };
}

function readManifest(path) {
    checkDirectoryTree(dirname(path));
    if (plainItem(path, 'file').size > maxManifestBytes) throw new Error('Release manifest is too large');
    const envelope = readFileSync(path);
    if (envelope.length <= 64 || envelope.length > maxManifestBytes ||
        !verify(null, envelope.subarray(64), publicKey, envelope.subarray(0, 64))) {
        throw new Error('Invalid Ed25519 release signature');
    }
    const manifest = JSON.parse(envelope.subarray(64).toString('utf8'));
    if (manifest.schema !== schema || !Array.isArray(manifest.files) || manifest.files.length !== inventory.length) {
        throw new Error('Unexpected release manifest format or inventory');
    }
    checkVersion(manifest.version);
    return manifest;
}

async function verifyRelease(manifest, roots) {
    for (const [index, { root, path }] of inventory.entries()) {
        const entry = manifest.files[index];
        if (entry.root !== root || entry.path !== path || !Number.isSafeInteger(entry.bytes) ||
            entry.bytes <= 0 || !/^[0-9a-f]{64}$/.test(entry.sha256)) {
            throw new Error(`Invalid release entry: ${root}/${path}`);
        }
        const actual = await measure(roots[root], path);
        if (actual.bytes !== entry.bytes || actual.sha256 !== entry.sha256) {
            throw new Error(`Release file mismatch: ${root}/${path}`);
        }
    }
}

async function main([command, ...args]) {
    if (command === 'header' && args.length === 1) {
        const entries = inventory.map(({ root, path }) => `    { "${root}", "${path}", L"${path}" },`);
        const bytes = pin.match(/../g).map(byte => '0x' + byte);
        writeFileSync(args[0], [
            `inline constexpr unsigned char release_key[] = { ${bytes.join(', ')} };`,
            'inline constexpr ReleaseFile release_files[] = {', ...entries, '};', '',
        ].join('\n'));
        return;
    }
    if (command === 'sign' && args.length === 4) {
        const [version, keyFile, clientRoot, reshadeRoot] = args;
        checkVersion(version);
        const roots = { client: resolve(clientRoot), reshade: resolve(reshadeRoot) };
        const privateKey = createPrivateKey(readFileSync(keyFile));
        if (!createPublicKey(privateKey).equals(publicKey)) throw new Error('Wrong release signing key');
        const files = [];
        for (const item of inventory) files.push({ ...item, ...await measure(roots[item.root], item.path) });
        const payload = Buffer.from(JSON.stringify({ schema, version, files }));
        const envelope = Buffer.concat([sign(null, payload, privateKey), payload]);
        writeFileSync(join(roots.client, manifestName), envelope, { flag: 'wx' });
        console.log(version);
        return;
    }
    if (command === 'verify' && (args.length === 2 || args.length === 3)) {
        const roots = { client: resolve(args[0]), reshade: resolve(args[1]) };
        const manifest = readManifest(args[2] ? resolve(args[2]) : join(roots.client, manifestName));
        await verifyRelease(manifest, roots);
        console.log(manifest.version);
        return;
    }
    throw new Error('Usage: header <output> | sign <version> <private-key> <client> <reshade> | verify <client> <reshade> [manifest]');
}

main(process.argv.slice(2)).catch(error => {
    console.error(error.message);
    process.exitCode = 1;
});
