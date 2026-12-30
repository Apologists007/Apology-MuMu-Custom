import assert from 'node:assert/strict';
import { execFileSync } from 'node:child_process';
import { createPrivateKey, createPublicKey, sign, verify } from 'node:crypto';
import { lstat, mkdir, readFile, readdir, stat, writeFile } from 'node:fs/promises';
import { join, resolve, sep } from 'node:path';
import { fileDigest, signPackage } from '../server/apology-license/scripts/release-package.mjs';

export const catalogName = 'Apology.components';
export const packageLimit = 1024 * 1024 * 1024;
const fixed = [
    'generic/ApologyPlugin.dll', 'generic/ApologyCapture.exe', 'ApologyVulkan/ReShade64.dll',
    'ApologyVulkan/ReShade64.json', 'ApologyLauncher.exe', 'ApologyUpdater.exe', 'ApologyBootstrap.exe',
];
const versionPattern = /^(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})\.(0|[1-9][0-9]{0,7})$/;

export function pathAllowed(path) {
    return fixed.includes(path) || (path.length <= 180 &&
        /^(ApologyDefaults|ApologyModules)\//.test(path) && path.split('/').every(part =>
            /^[a-z0-9_. ()+!@,\[\]&-]+$/i.test(part) && !/^ |[. ]$/.test(part) &&
            !/^(?:con|prn|aux|nul|com[0-9]|lpt[0-9])(?:\.|$)/i.test(part)));
}

export async function trust(publicConfig, keyFile, output) {
    const repository = resolve(import.meta.dirname, '..');
    for (const path of [repository, output])
        assert.ok(!resolve(keyFile).toLowerCase().startsWith(resolve(path).toLowerCase() + sep), 'Keep the private key outside sources and artifacts');
    const { public_key: x, kid, audience: aud, test } = JSON.parse(await readFile(publicConfig, 'utf8'));
    assert.equal(test, false);
    assert.equal(aud, 'apology.release.prod');
    const publicKey = createPublicKey({key:{kty:'OKP',crv:'Ed25519',x},format:'jwk'});
    const key = createPrivateKey(await readFile(keyFile));
    assert.ok(publicKey.equals(createPublicKey(key)), 'Wrong signing key');
    return {publicKey, key, kid, aud};
}

async function files(directory, relative) {
    const output = [];
    const root = join(directory, relative);
    const info = await lstat(root).catch(error => { if (error.code !== 'ENOENT') throw error; });
    if (!info) return output;
    assert.ok(info.isDirectory() && !info.isSymbolicLink(), relative);
    for (const entry of await readdir(root, {withFileTypes:true})) {
        const path = relative + '/' + entry.name;
        assert.ok(pathAllowed(path), 'Invalid component path: ' + path);
        if (entry.isDirectory()) output.push(...await files(directory, path));
        else {
            assert.ok(entry.isFile(), 'Only regular files are supported: ' + path);
            output.push(path);
        }
    }
    return output;
}

function validate(catalog) {
    assert.equal(catalog.schema, 'Apology.Windows.Components/1');
    assert.match(catalog.version, versionPattern);
    assert.ok(catalog.files.length <= 8000, 'Too many components');
    const seen = new Map();
    const parents = new Map();
    for (const entry of catalog.files) {
        const {path, bytes, sha256} = entry;
        assert.ok(pathAllowed(path) && !seen.has(path.toLowerCase()), path);
        assert.ok(Number.isSafeInteger(bytes) && bytes >= 0 && bytes <= packageLimit, path);
        assert.match(sha256, /^[a-f0-9]{64}$/);
        seen.set(path.toLowerCase(), path);
        for (let pos = path.indexOf('/'); pos !== -1; pos = path.indexOf('/', pos+1)) {
            const parent = path.slice(0,pos), folded = parent.toLowerCase();
            assert.ok(!parents.has(folded) || parents.get(folded) === parent, parent);
            parents.set(folded,parent);
        }
    }
    for (const key of parents.keys()) assert.ok(!seen.has(key), key);
    for (const path of [...fixed,'ApologyDefaults/inventory.json']) assert.equal(seen.get(path.toLowerCase()), path);
    return catalog;
}

async function inspect(directory, path) {
    const full = join(directory,path);
    const info = await lstat(full);
    assert.ok(info.isFile(), path);
    return {path, bytes:info.size, sha256:Buffer.from(await fileDigest(full),'base64url').toString('hex')};
}

export async function makeCatalog(directory, version, key) {
    const paths = [...fixed, ...await files(directory,'ApologyDefaults'), ...await files(directory,'ApologyModules')];
    const entries = [];
    for (const path of paths.sort()) entries.push(await inspect(directory,path));
    const data = Buffer.from(JSON.stringify(validate({schema:'Apology.Windows.Components/1',version,files:entries})));
    const envelope = Buffer.concat([sign(null,data,key),data]);
    assert.ok(envelope.length <= 2*1024*1024, 'Catalog exceeds size limit');
    await writeFile(join(directory,catalogName),envelope,{flag:'wx'});
    return entries;
}

async function signedJson(directory, name, publicKey) {
    const data = await readFile(join(directory,name));
    assert.ok(data.length > 64 && data.length <= 2*1024*1024, name);
    assert.ok(verify(null,data.subarray(64),publicKey,data.subarray(0,64)), name);
    return JSON.parse(data.subarray(64));
}

export async function readCatalog(directory, publicKey) {
    const catalog = validate(await signedJson(directory,catalogName,publicKey));
    const launch = await signedJson(directory,'Apology.release',publicKey);
    assert.equal(launch.version,catalog.version);
    assert.equal(launch.schema,'Apology.Windows.Release/1');
    for (const entry of catalog.files) {
        assert.deepEqual(await inspect(directory,entry.path),entry);
        const core = launch.files.find(row=>row.path===entry.path);
        if (core) {
            assert.equal(core.bytes,entry.bytes);
            assert.equal(core.sha256,entry.sha256);
        }
    }
    return {catalog, launch};
}

export function archiveFiles(directory, archive, entries, compression='deflate') {
    // NUL list prevents option interpretation and Windows command-line length overflow.
    execFileSync('tar.exe',['--format','zip','--options','zip:compression='+compression,'-cf',archive,
        '-C',directory,'--null','-T','-'],{input:Buffer.from(entries.join('\0')+'\0'),stdio:['pipe','inherit','inherit']});
}

export async function prepareComponents(base, target, output, signing, repair=false) {
    const after = await readCatalog(target,signing.publicKey);
    const version = after.catalog.version;
    let selected = after.catalog.files;
    let packageVersion = version + '-repair';
    if (!repair) {
        const before = await readCatalog(base,signing.publicKey);
        const previousVersion = before.catalog.version;
        const previous = previousVersion.split('.').map(Number);
        const current = version.split('.').map(Number);
        const diff = current.findIndex((value,index)=>value!==previous[index]);
        assert.ok(diff>=0 && current[diff]>previous[diff], 'Target version must be newer');
        for (const file of before.launch.files) {
            if (!fixed.includes(file.path))
                assert.deepEqual(after.launch.files.find(row=>row.path===file.path), file, 'Full setup required for '+file.path);
        }
        const older = new Map(before.catalog.files.map(entry=>[entry.path.toLowerCase(),entry]));
        for (const entry of after.catalog.files) {
            const old = older.get(entry.path.toLowerCase());
            assert.ok(!old || old.path===entry.path, 'Path case changes require an intermediate version: '+entry.path);
        }
        assert.deepEqual(after.catalog.files.find(entry=>entry.path==='ApologyBootstrap.exe'),older.get('apologybootstrap.exe'),
            'Preserve the bootstrap from the deployed epoch');
        selected = selected.filter(entry=>older.get(entry.path.toLowerCase())?.sha256!==entry.sha256);
        packageVersion = version+'-ota.'+previousVersion;
    } else selected = selected.filter(entry=>entry.path!=='ApologyBootstrap.exe');
    await mkdir(output);
    const archive = join(output,'Apology-'+packageVersion+'.zip');
    archiveFiles(target,archive,[catalogName,'Apology.release', ...selected.map(entry=>entry.path)]);
    assert.ok((await stat(archive)).size<=packageLimit, 'Component ZIP exceeds the 1 GiB limit');
    const manifest = join(output,'manifest.jws');
    await signPackage({version:packageVersion,archive,output:manifest,...signing});
    return {version:packageVersion,archive,manifest,files:selected.length};
}

if (process.argv[1] && resolve(process.argv[1]) === resolve(import.meta.filename)) {
    const [command, ...args] = process.argv.slice(2);
    if (command === 'catalog') {
        const [directory,version,config,key] = args;
        await makeCatalog(resolve(directory),version,(await trust(config,key,directory)).key);
    } else if (command === 'archive') {
        const [directory,archive,config,key] = args;
        const {catalog} = await readCatalog(resolve(directory),(await trust(config,key,directory)).publicKey);
        const modules = catalog.files.filter(entry=>entry.path.startsWith('ApologyModules/')).map(entry=>entry.path);
        if (modules.length) archiveFiles(resolve(directory),resolve(archive),modules);
    } else throw Error('Use catalog or archive');
}
