import assert from 'node:assert/strict';
import {spawn} from 'node:child_process';
import {createHash} from 'node:crypto';
import {readFile, rm} from 'node:fs/promises';
import {createServer} from 'node:http';
import {join, resolve} from 'node:path';

const [program, archive, testFolder] = process.argv.slice(2).map(path => resolve(path));
const contents = await readFile(archive);
const digest = createHash('sha256').update(contents).digest('base64url');

for (const mode of ['retry', 'pause', 'cancel', 'digest', 'range']) {
  const ranges = [];
  let throttle = 0;
  const server = createServer((request, response) => {
    const range = /^bytes=(\d+)-(\d+)$/.exec(request.headers.range ?? '');
    if (!range) return response.writeHead(400).end();
    const start = Number(range[1]), end = Number(range[2]);
    ranges.push({start, time:Date.now()});
    if (mode === 'retry' && ranges.length === 2) {
      throttle = Date.now();
      return response.writeHead(429, {'Retry-After':'2'}).end();
    }
    response.writeHead(206, {'Content-Type':'application/zip', 'Content-Length':end-start+1,
      'Content-Range':`bytes ${mode === 'range' ? start+1 : start}-${end}/${contents.length}`});
    if (mode === 'digest') {
      const invalid = Buffer.from(contents);
      invalid[0] ^= 1;
      return response.end(invalid);
    }
    if (ranges.length === 1) {
      response.write(contents.subarray(start,192*1024));
      const timer = setTimeout(() => {
        if (mode === 'retry') response.destroy();
        else response.end(contents.subarray(192*1024,end+1));
      },350);
      response.once('close',() => clearTimeout(timer));
    } else response.end(contents.subarray(start,end+1));
  });
  await new Promise((ok,reject) => { server.once('error',reject); server.listen(0,'127.0.0.1',ok); });
  const part = join(testFolder, `${mode}.part`);
  try {
    const executable = spawn(program, ['--offline-transfer',part,String(contents.length),digest,mode], {
      windowsHide:true, env:{...process.env,APOLOGY_SETUP_TEST_PORT:String(server.address().port)},
      signal:AbortSignal.timeout(25000),
    });
    const status = await new Promise((ok,reject) => { executable.once('error',reject); executable.once('exit',ok); });
    assert.equal(status,mode === 'digest' || mode === 'range' ? 1 : 0,mode);
    const result = await readFile(part);
    if (mode === 'range') assert.equal(result.length,0);
    else if (mode === 'digest') assert.equal(result.length,contents.length);
    else if (mode === 'cancel') {
      assert.equal(ranges.length,1);
      assert.ok(result.length > 0 && result.length < contents.length);
    } else {
      assert.ok(ranges[1].start > 0);
      assert.deepEqual(result,contents);
      if (mode === 'retry') {
        assert.equal(ranges[1].start,ranges[2].start);
        assert.ok(ranges[2].time-throttle >= 1950,'Retry-After was ignored');
      }
    }
    console.log(`WinHTTP ${mode}: PASS`);
  } finally {
    server.closeAllConnections();
    await new Promise(ok => server.close(ok));
    await rm(part,{force:true});
  }
}
