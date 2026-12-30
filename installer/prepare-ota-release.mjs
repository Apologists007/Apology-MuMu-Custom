import { resolve, join } from 'node:path';
import { mkdir } from 'node:fs/promises';
import { prepareComponents, trust } from './components.mjs';

const [target, output, publicConfig, key, ...bases] = process.argv.slice(2).map(path=>resolve(path));
if (!key) throw Error('Usage: node installer/prepare-ota-release.mjs NEW_STAGE OUTPUT PUBLIC_JSON PRIVATE_PEM [OLD_STAGE ...]');
const signing = await trust(publicConfig,key,output);
await mkdir(output);
const packages = [await prepareComponents(null,target,join(output,'repair'),signing,true)];
for (const [index,base] of bases.entries())
    packages.push(await prepareComponents(base,target,join(output,'from-'+(index+1)),signing));
process.stdout.write(JSON.stringify(packages,null,2)+'\n');
