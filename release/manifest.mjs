import { createHash, createPrivateKey, createPublicKey, sign, verify } from 'node:crypto';
import { createReadStream, lstatSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join, resolve, dirname, posix } from 'node:path';

const network = process.env.APOLOGY_NETWORK_RELEASE_PUBLIC;
const policy = JSON.parse(readFileSync(new URL(network ? 'network-files.json' : 'files.json', import.meta.url), 'utf8'));
const pin = readFileSync(network || new URL('release-public.hex', import.meta.url), 'utf8').trim();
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
const externalClientFiles = new Set(['Bluestacks.exe', 'HD-Player.exe', 'Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'platforms/qwindows.dll']);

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

function checkPackageInventory(root, files) {
    checkDirectoryTree(root);
    const expected = new Map();
    for (const file of files) {
        expected.set(file, 'file');
        for (let dir = posix.dirname(file); dir !== '.'; dir = posix.dirname(dir)) {
            expected.set(dir, 'directory');
        }
    }

    function inspect(directory) {
        for (const name of readdirSync(join(root, directory))) {
            const path = directory ? `${directory}/${name}` : name;
            const kind = expected.get(path);
            if (!kind) throw new Error(`Unexpected entry in release package: ${join(root, path)}`);
            plainItem(join(root, path), kind);
            expected.delete(path);
            if (kind === 'directory') inspect(path);
        }
    }

    inspect('');
    if (expected.size) throw new Error(`Missing package entry: ${join(root, expected.keys().next().value)}`);
}

function packageRoots(packagePath, signed) {
    const root = resolve(packagePath);
    checkDirectoryTree(root);
    const scopes = Object.keys(policy);
    for (const name of readdirSync(root)) {
        if (!scopes.includes(name)) throw new Error(`Unexpected entry in release package: ${join(root, name)}`);
    }
    return Object.fromEntries(scopes.map(scope => {
        const path = join(root, scope);
        const files = signed && scope === 'client' ? [...policy[scope], manifestName] : policy[scope];
        checkPackageInventory(path, files);
        return [scope, path];
    }));
}

function checkSecrets(bytes, path, privateMaterial) {
    const checks = [
        /-----BEGIN (?:[A-Z0-9]+ )*PRIVATE KEY-----\s*[A-Za-z0-9+/]{24,}/,
        /(?:AKIA|ASIA)[A-Z0-9]{16}(?![A-Z0-9])|(?:gh[pousr]_[A-Za-z0-9]{36,}|github_pat_[A-Za-z0-9_]{60,})/,
        /[A-Z]:[\\/]Users[\\/](?!(?:Default|Public)[\\/])[^\\/\x00-\x1f]+[\\/]/i,
    ];
    const views = [bytes.toString('latin1'), bytes.toString('utf16le'), bytes.subarray(1).toString('utf16le')];
    if (privateMaterial.some(pattern => bytes.includes(pattern)) ||
        views.some(view => checks.some(pattern => pattern.test(view)))) {
        throw new Error(`Potential private key, credential or user profile path in release file: ${path}`);
    }
}

async function measure(root, path, privateMaterial) {
    const file = join(root, path);
    checkDirectoryTree(dirname(file));
    const { size } = plainItem(file, 'file');
    const hash = createHash('sha256');
    if (privateMaterial) {
        const content = readFileSync(file);
        if (content.length !== size || size === 0) throw new Error(`Incomplete file: ${file}`);
        checkSecrets(content, path, privateMaterial);
        return { bytes: size, sha256: hash.update(content).digest('hex') };
    }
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

async function verifyRelease(manifest, roots, stageOnly = false) {
    for (const [index, { root, path }] of inventory.entries()) {
        const entry = manifest.files[index];
        if (entry.root !== root || entry.path !== path || !Number.isSafeInteger(entry.bytes) ||
            (entry.bytes <= 0 && !(network && entry.bytes === 0 && externalClientFiles.has(path))) || !/^[0-9a-f]{64}$/.test(entry.sha256)) {
            throw new Error(`Invalid release entry: ${root}/${path}`);
        }
        if (stageOnly && externalClientFiles.has(path) && entry.bytes === 0) continue;
        const actual = await measure(roots[root], path);
        if ((entry.bytes && actual.bytes !== entry.bytes) || actual.sha256 !== entry.sha256) {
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
    if (command === 'sign-network' && network && args.length === 4) {
        const [version, keyFile, client, factoryInventory] = args;
        checkVersion(version);
        const raw = readFileSync(factoryInventory);
        if (createHash('sha256').update(raw).digest('hex') !== '61a4eecca89202d8824cca1b9821a2ec6375a356fec2b267417706dcb59a0569') {
            throw new Error('Unrecognized factory XANTARES inventory');
        }
        const reference = new Map([...raw.toString('utf8').matchAll(/^([a-f0-9]{64})  client\\(.+)\r?$/gm)]
            .map(match => [match[2].trimEnd().replaceAll('\\', '/'), match[1]]));
        const own = policy.client.filter(path => !externalClientFiles.has(path));
        checkPackageInventory(resolve(client), own);
        const privateKey = createPrivateKey(readFileSync(keyFile));
        if (!createPublicKey(privateKey).equals(publicKey)) throw new Error('Wrong release signing key');
        const seed = privateKey.export({format: 'der', type: 'pkcs8'}).subarray(-32);
        const files = [];
        for (const item of inventory) {
            const sha256 = reference.get(item.path);
            if (externalClientFiles.has(item.path)) {
                if (!/^[a-f0-9]{64}$/.test(sha256)) throw new Error(`Missing factory file ${item.path}`);
                files.push({...item, bytes: 0, sha256});
            } else files.push({...item, ...await measure(resolve(client), item.path, [seed, Buffer.from(seed.toString('hex')), Buffer.from(seed.toString('base64url'))])});
        }
        const payload = Buffer.from(JSON.stringify({schema, version, files}));
        writeFileSync(join(client, manifestName), Buffer.concat([sign(null, payload, privateKey), payload]), {flag: 'wx'});
        return;
    }
    if (command === 'sign' && args.length === 3) {
        const [version, keyFile, packagePath] = args;
        checkVersion(version);
        const roots = packageRoots(packagePath, false);
        const privateKey = createPrivateKey(readFileSync(keyFile));
        if (!createPublicKey(privateKey).equals(publicKey)) throw new Error('Wrong release signing key');
        const privateDer = privateKey.export({ format: 'der', type: 'pkcs8' });
        const seed = privateDer.subarray(-32);
        const privateMaterial = [seed, Buffer.from(seed.toString('hex')), Buffer.from(seed.toString('hex').toUpperCase()),
            Buffer.from(seed.toString('base64').replace(/=+$/, '')), Buffer.from(seed.toString('base64url'))];
        const files = [];
        for (const item of inventory) {
            files.push({ ...item, ...await measure(roots[item.root], item.path, privateMaterial) });
        }
        const payload = Buffer.from(JSON.stringify({ schema, version, files }));
        const envelope = Buffer.concat([sign(null, payload, privateKey), payload]);
        writeFileSync(join(roots.client, manifestName), envelope, { flag: 'wx' });
        console.log(version);
        return;
    }
    if (command === 'verify-network-stage' && network && args.length === 1) {
        const client = resolve(args[0]);
        const manifest = readManifest(join(client, manifestName));
        await verifyRelease(manifest, {client}, true);
        console.log(manifest.version);
        return;
    }
    if (command === 'verify-package' && args.length === 1) {
        const roots = packageRoots(args[0], true);
        const manifest = readManifest(join(roots.client, manifestName));
        await verifyRelease(manifest, roots);
        console.log(manifest.version);
        return;
    }
    if (command === 'verify' && (args.length === 2 || args.length === 3)) {
        const roots = { client: resolve(args[0]), reshade: resolve(args[1]) };
        const manifest = readManifest(args[2] ? resolve(args[2]) : join(roots.client, manifestName));
        await verifyRelease(manifest, roots);
        console.log(manifest.version);
        return;
    }
    throw new Error('Usage: header <output> | sign <version> <private-key> <package> | verify-package <package> | verify <client> <reshade> [manifest]');
}

main(process.argv.slice(2)).catch(error => {
    console.error(error.message);
    process.exitCode = 1;
});
