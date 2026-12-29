import {execFileSync} from 'node:child_process';
import {generateKeyPairSync} from 'node:crypto';
import {mkdir, readFile, writeFile} from 'node:fs/promises';
import {join, resolve} from 'node:path';
import {packFixture} from '../server/apology-license/scripts/release-package.mjs';

const folder = resolve(process.argv[2]);
const license = JSON.parse(await readFile(process.argv[3], 'utf8'));
await mkdir(folder);
const keys = generateKeyPairSync('ed25519');
const config = {origin:license.license_origin.replace('apology-license-prod.','apology-download-prod.'),
  kid:'fixture-offline', public_key:keys.publicKey.export({format:'jwk'}).x, audience:'apology.release.prod', test:true};
const {archive} = await packFixture({version:'0.0.1-test',output:join(folder,'generated'),key:keys.privateKey,
  kid:config.kid,aud:config.audience});
const good = await readFile(archive);
const corrupt = Buffer.from(good);
corrupt[0] ^= 1;
const traversal = Buffer.from(good);
const input = Buffer.from('README.txt'), output = Buffer.from('../KEY.txt');
for (let found = traversal.indexOf(input); found !== -1; found = traversal.indexOf(input, found + input.length)) {
  output.copy(traversal, found);
}
await Promise.all([
  writeFile(join(folder,'good.zip'),good),writeFile(join(folder,'corrupt.zip'),corrupt),
  writeFile(join(folder,'traversal.zip'),traversal),writeFile(join(folder,'delivery-public.json'),JSON.stringify(config)),
]);
execFileSync('tar.exe',['-tf',join(folder,'good.zip')]);
