import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { generateKeyPairSync, randomUUID } from 'node:crypto';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
import { createInterface } from 'node:readline';
import { fileURLToPath, pathToFileURL } from 'node:url';

const stand = fileURLToPath(new URL('../../build/licensing-test/apology-license-stand.exe', import.meta.url));
const [mode, source, providerFlag, ...extra] = process.argv.slice(2);
const environment = mode === '--production' ? 'prod' : 'staging';
const remote = ['--staging', '--production'].includes(mode);
const softwareKey = providerFlag === '--software-key';
assert.ok((mode === '--local' || remote) && source && !extra.length &&
  (providerFlag === undefined || (!remote && softwareKey)),
  'Usage: node backend.mjs --local SERVER_DIR [--software-key] | --staging CLIENT_PUBLIC_JSON | --production CLIENT_PUBLIC_JSON');
const windows = 'apology.windows';
const pass = message => console.log(`PASS ${message}`);

async function localBackend(serverDir) {
  execFileSync(stand, ['--vector', join(serverDir, 'fixtures/v1/vectors.json')], { stdio: 'inherit' });
  process.chdir(serverDir);
  execFileSync(process.execPath, ['scripts/build.mjs']);
  const { local } = await import(pathToFileURL(join(serverDir, 'scripts/local-env.mjs')).href);
  const {packFixture} = await import(pathToFileURL(join(serverDir, 'scripts/release-package.mjs')).href);
  const keys = generateKeyPairSync('ed25519');
  const audRelease = 'apology.release.test', kid = 'fixture-01';
  const temp = mkdtempSync(join(tmpdir(), 'apology-sdk-download-'));
  const fixture = await packFixture({version:'1.0.0-test', output:join(temp,'fixture'), key:keys.privateKey,kid,aud:audRelease});
  const contents = readFileSync(fixture.archive);
  rmSync(temp,{recursive:true,force:true});
  const server = await local({ publicPort: 0, releaseTrust:{RELEASE_KID:kid, RELEASE_AUD:audRelease,
    RELEASE_PUBLIC:keys.publicKey.export({format:'jwk'}).x} });
  const { AUD: aud, ROOT_KID: root_kid, ROOT_PUBLIC: root_public_key, KEYSET: keyset } = server.tc.bindings;
  return {
    config: { aud, root_kid, root_public_key, keyset, software_key: softwareKey }, origin: (await server.mf.ready).origin,
    adminOrigin: server.adminOrigin, adminFetch: (...args) => server.admin.fetch(...args),
    release: {server, fixture, contents},
    close: () => server.mf.dispose(),
  };
}

function remoteBackend(publicFile) {
  const config = JSON.parse(readFileSync(publicFile, 'utf8'));
  assert.equal(config.aud, 'apology.license.' + environment);
  const origin = new URL(config.license_origin).origin;
  const host = new URL(origin).hostname;
  assert.ok(origin.startsWith('https://') && /^apology-license-(staging|prod)\.[a-z0-9-]+\.workers\.dev$/.test(host) &&
    host.startsWith('apology-license-' + environment + '.') && origin === config.license_origin);
  const adminOrigin = origin.replace('apology-license-', 'apology-admin-');
  const sessionVariable = environment === 'prod' ? 'APOLOGY_PRODUCTION_ACCESS_COOKIE' : 'APOLOGY_STAGING_ACCESS_COOKIE';
  const cliToken = environment === 'prod' ? process.env.APOLOGY_PRODUCTION_ACCESS_TOKEN : undefined;
  const session = process.env[sessionVariable];
  assert.ok(cliToken || session, 'Provide an authorized Cloudflare Access session via ' + sessionVariable);
  delete process.env[sessionVariable];
  delete process.env.APOLOGY_PRODUCTION_ACCESS_TOKEN;
  const authentication = cliToken ? { 'cf-access-token': cliToken } : { Cookie: 'CF_Authorization=' + session };
  return {
    config, origin, adminOrigin,
    adminFetch: (url, options) => fetch(url, {
      ...options, redirect: 'manual', signal: AbortSignal.timeout(15000),
      headers: { ...options.headers, ...authentication },
    }),
    close: async () => {},
  };
}

function startStand(backend) {
  const child = spawn(stand, ['--backend-session'], { stdio: ['pipe', 'pipe', 'inherit'], windowsHide: true });
  const closed = new Promise((resolve, reject) => {
    child.once('error', reject);
    child.once('exit', code => code === 0 ? resolve() : reject(Error(`Windows stand exit ${code}`)));
  });
  closed.catch(() => {});
  child.stdin.on('error', () => {});
  const lines = createInterface({ input: child.stdout })[Symbol.asyncIterator]();
  const write = command => child.stdin.write(`${JSON.stringify(command)}\n`);
  let lostProof;
  let replayed = false;
  async function receive() {
    for (;;) {
      const line = await lines.next();
      assert.ok(!line.done, 'Windows stand ended without a result');
      const message = JSON.parse(line.value);
      if (!message.route) return message;
      assert.ok(!remote && ['/v1/keyset', '/v1/challenges', '/v1/exchanges'].includes(message.route));
      const method = message.route === '/v1/keyset' ? 'GET' : 'POST';
      const response = await fetch(backend.origin + message.route, {
        method, headers: { 'Content-Type': 'application/json' }, redirect: 'manual',
        signal: AbortSignal.timeout(15000),
        ...(method === 'POST' ? { body: message.body } : {}),
      });
      let body = await response.text();
      let status = response.status;
      // Drop the first successful answer after D1 commits, then require the exact same exchange.
      if (message.route === '/v1/exchanges' && !replayed && status === 200) {
        if (lostProof === undefined) {
          lostProof = message.body;
          body = '';
          status = 0;
        } else {
          assert.equal(message.body, lostProof, 'Lost response must replay the same exchange');
          replayed = true;
        }
      }
      const header = name => response.headers.get(name) ?? '';
      const rejected = Buffer.byteLength(body) > message.limit;
      write({ status, body: rejected ? '' : body, rejected, content_type: header('Content-Type'),
        request_id: header('X-Request-Id'), retry_after: header('Retry-After') });
    }
  }
  return {
    async command(command) { write(command); return receive(); },
    async close() { write({ action: 'exit' }); child.stdin.end(); await closed; },
    replayed: () => replayed,
  };
}

const backend = remote ? remoteBackend(resolve(source)) : await localBackend(resolve(source));
const admin = async (path, method = 'GET', body, expected = 200) => {
  const reply = await backend.adminFetch(backend.adminOrigin + '/admin/v1' + path, {
    method, headers: { Origin: backend.adminOrigin, 'X-Apology-CSRF': '1',
      'Idempotency-Key': randomUUID(), 'Content-Type': 'application/json' },
    ...(body === undefined ? {} : { body: JSON.stringify(body) }),
  });
  const isJson = /^application\/json\b/i.test(reply.headers.get('Content-Type') ?? '');
  const result = isJson ? await reply.json() : null;
  const requestId = reply.headers.get('X-Request-Id') ?? reply.headers.get('CF-Ray');
  assert.equal(reply.status, expected, `${method} ${path}: ${result?.error?.code ?? 'unexpected admin HTTP status'} (${requestId ?? 'no request ID'})`);
  assert.ok(result, `${method} ${path}: expected a JSON response`);
  return result;
};
const standProcess = startStand(backend);
const grant = { features: ['win.core'], expires_at: environment === 'prod' ? Math.floor(Date.now() / 1000) + 1800 : null, max_devices: 1 };
const allowed = 0, denied = 1, featureMissing = 2, expired = 3, serverError = 13;
const check = async (action, status, code, options = {}) => {
  const reply = await standProcess.command({ action, ...options });
  assert.equal(reply.status, status, `${action} returned status ${reply.status} (${reply.code})`);
  if (code) assert.equal(reply.code, code, action);
  return reply;
};

async function sdkDownload() {
  const {server, fixture, contents} = backend.release;
  const customer = await admin('/customers', 'POST', {reference:`sdk-download-${randomUUID()}`,email:null}, 201);
  const license = await admin('/licenses','POST',{customer_id:customer.id,grants:[{...grant,product:windows}]},201);
  let release = await admin('/releases','POST',{manifest:fixture.signed},201);
  const stored = await server.bucket.put(`releases/${release.version}/${release.sha256}.zip`,contents,{storageClass:'Standard'});
  release = await admin(`/releases/${release.id}/seal`,'PATCH',{etag:stored.etag,expected_revision:release.revision,reason:'Local SDK test'});
  await admin(`/releases/${release.id}`,'PATCH',{state:'published',expected_revision:release.revision,reason:'Local SDK test'});
  await admin('/releases/control','PATCH',{enabled:true,expected_revision:1,reason:'Local SDK test'});
  const range = 'bytes=0-255';
  const native = await standProcess.command({action:'download',license_key:license.license_key,version:release.version,range});
  assert.equal(native.status,allowed);
  const opened = await server.download.fetch('http://localhost/v1/download-sessions',{method:'POST',
    headers:{'Content-Type':'application/json'},body:JSON.stringify(native.session)});
  assert.equal(opened.status,201,opened.status===201?'':await opened.text());
  const session = await opened.json();
  assert.equal(session.manifest,fixture.signed);
  const stream = await server.download.fetch(`http://localhost/v1/downloads/${session.session_id}/archive`,{headers:native.headers});
  assert.equal(stream.status,206);
  assert.deepEqual(Buffer.from(await stream.arrayBuffer()),contents.subarray(0,256));
  pass('Windows SDK signs a Download Worker session and byte range using the activated device');
}

let license, customer, owner;
try {
  if (remote) {
    const keyset = await fetch(`${backend.origin}/v1/keyset`, { redirect: 'manual', signal: AbortSignal.timeout(15000) });
    assert.equal(keyset.status, 200, 'Public keyset is available without Access');
    assert.equal((await keyset.json()).keyset, backend.config.keyset, 'Published keyset matches the client config');
    for (const path of ['/', '/app.js', '/admin/v1/customers']) {
      const reply = await fetch(backend.adminOrigin + path, { redirect: 'manual', signal: AbortSignal.timeout(15000) });
      const allowedStatuses = environment === 'prod' ? [302, 303, 307] : [302, 303, 307, 401, 403];
      assert.ok(allowedStatuses.includes(reply.status), `Access must protect ${path}`);
      if (reply.status < 400) {
        const location = new URL(reply.headers.get('Location') ?? '/', backend.adminOrigin);
        assert.ok(location.hostname.endsWith('.cloudflareaccess.com') || location.pathname.startsWith('/cdn-cgi/access/'));
      }
    }
    const panel = await backend.adminFetch(backend.adminOrigin + '/', { method: 'GET' });
    assert.equal(panel.status, 200, 'Panel available after Access login');
    pass('public keyset and Access gate on the panel, assets and API');
    if (environment === 'prod') {
      const identity = await backend.adminFetch(backend.adminOrigin + '/whoami', { method: 'GET' });
      assert.equal(identity.status, 200, 'Worker accepts the production Access identity');
      const { iss, sub } = await identity.json();
      assert.ok(iss && sub, 'Access attributes missing');
      owner = iss + '|' + sub;
      const withoutCsrf = await backend.adminFetch(backend.adminOrigin + '/admin/v1/customers', { method: 'POST' });
      assert.equal(withoutCsrf.status, 403, 'Owner requests without CSRF must be blocked');
      assert.equal((await withoutCsrf.json()).error.code, 'ADMIN_FORBIDDEN');
      pass('production Access identity and authenticated CSRF rejection');
    }
  }
  const { items } = await admin('/policies');
  const build = Math.max(100, items.find(item => item.product === windows).min_build);
  assert.ok((await standProcess.command({ ...backend.config, build })).ready);
  const reason = 'Windows backend interoperability test';
  const reference = 'windows-lab-' + randomUUID();
  customer = await admin('/customers', 'POST', { reference, email: null, reason }, 201);
  if (environment === 'prod') pass('created isolated test customer ' + reference);
  const issued = await admin('/licenses', 'POST', { customer_id: customer.id,
    grants: [{ product: windows, ...grant }], reason }, 201);
  license = issued.license;
  const activation = { license_key: issued.license_key };
  const first = await check('activate', allowed, null, activation);
  assert.ok(first.activation_id);
  if (!remote) assert.ok(standProcess.replayed());
  pass(remote ? 'CNG activation over WinHTTP TLS' : 'CNG activation and exact retry after lost D1 response');
  assert.equal((await check('launch', allowed)).activation_id, first.activation_id);
  await check('check', allowed);
  await check('check', featureMissing, null, { capture: true });
  pass('refresh and offline DPAPI reopen, including unlicensed feature');

  const changeGrant = (state, updates = {}) => admin(`/licenses/${license.id}/grants/${windows}`, 'PATCH', {
    ...grant, ...updates, state, expected_revision: license.revision, reason,
  });
  if (environment === 'prod') {
    const expiresAt = grant.expires_at + 900;
    license = await changeGrant('active', { expires_at: expiresAt, features: ['win.capture', 'win.core'] });
    const updated = license.grants.find(item => item.product === windows);
    assert.equal(updated.expires_at, expiresAt);
    assert.ok(updated.features.includes('win.capture'));
    await check('refresh', allowed);
    await check('check', allowed, null, { capture: true });
    grant.expires_at = expiresAt;
    pass('temporary license renewed and added right confirmed by a signed refresh');
  }
  license = await changeGrant('revoked');
  await check('check', allowed);
  await check('refresh', denied, 'LICENSE_REVOKED');
  await check('check', denied, 'LICENSE_REVOKED');
  license = await changeGrant('active');
  await check('refresh', allowed);
  pass('revocation takes effect on signed refresh; restoration works');

  const activations = await admin(`/licenses/${license.id}/activations`);
  const previous = activations.items.find(item => item.id === first.activation_id);
  assert.ok(previous, 'Admin API shows the Windows activation');
  assert.ok(['windows_tpm', 'windows_software'].includes(previous.provider));
  if (softwareKey) assert.equal(previous.provider, 'windows_software');
  pass(`backend recorded device provider ${previous.provider}`);
  await admin(`/activations/${previous.id}/reset`, 'POST', { expected_revision: previous.revision, reason });
  if (environment === 'prod') {
    const { items } = await admin('/audit?scope_id=' + previous.id);
    assert.ok(items.some(item => item.action === 'activation.reset' && item.actor === owner));
  }
  await check('refresh', denied, 'ACTIVATION_RESET');
  await check('check', denied, 'ACTIVATION_RESET');
  await check('activate', serverError, 'ACTIVATION_RETIRED', activation);
  const next = await check('activate', allowed, null, { ...activation, replacement: true });
  assert.ok(next.activation_id && next.activation_id !== first.activation_id);
  await check('check', allowed, null, { replacement: true });
  pass('device reset, retired-key rejection and activation on a new CNG key');
  if (!remote) {
    await check('check', expired, null, { replacement: true, expire: true });
    pass('offline refusal after seven days with simulated elapsed time');
    await sdkDownload();
  }
} finally {
  try {
    if (environment === 'prod' && license) {
      const current = await admin('/licenses/' + license.id);
      const revoked = await admin('/licenses/' + license.id + '/grants/' + windows, 'PATCH', {
        ...grant, state: 'revoked', expected_revision: current.revision, reason: 'Close production interoperability test',
      });
      assert.equal(revoked.grants.find(item => item.product === windows).effective_state, 'revoked');
      const { items } = await admin('/audit?scope_id=' + license.id);
      assert.ok(items.some(item => item.action === 'license.create' && item.actor === owner));
      assert.ok(items.some(item => item.action === 'grant.update' && item.actor === owner &&
        item.reason === 'Close production interoperability test'));
      pass('production test grant revoked and owner audit entries confirmed');
    }
  } finally {
    try {
      if (remote && customer) {
        const closed = await admin('/customers/' + customer.id, 'PATCH', { email: null, state: 'disabled',
          expected_revision: customer.revision, reason: 'Close Windows interoperability test' });
        assert.equal(closed.state, 'disabled');
        pass('test customer disabled');
      }
    } finally {
      try { await standProcess.close(); }
      finally { await backend.close(); }
    }
  }
}
