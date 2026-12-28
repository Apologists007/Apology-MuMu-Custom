import assert from 'node:assert/strict';
import { execFileSync, spawn } from 'node:child_process';
import { randomUUID } from 'node:crypto';
import { readFileSync } from 'node:fs';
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
  const server = await local({ publicPort: 0 });
  const { AUD: aud, ROOT_KID: root_kid, ROOT_PUBLIC: root_public_key, KEYSET: keyset } = server.tc.bindings;
  return {
    config: { aud, root_kid, root_public_key, keyset, software_key: softwareKey }, origin: (await server.mf.ready).origin,
    adminOrigin: server.adminOrigin, adminFetch: (...args) => server.admin.fetch(...args),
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
  const session = process.env[sessionVariable];
  assert.ok(session, 'Provide an authorized Cloudflare Access session via ' + sessionVariable);
  delete process.env[sessionVariable];
  return {
    config, origin, adminOrigin,
    adminFetch: (url, options) => fetch(url, {
      ...options, redirect: 'manual', signal: AbortSignal.timeout(15000),
      headers: { ...options.headers, Cookie: `CF_Authorization=${session}` },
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

let license, customer;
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
  }
  const { items } = await admin('/policies');
  const build = Math.max(100, items.find(item => item.product === windows).min_build);
  assert.ok((await standProcess.command({ ...backend.config, build })).ready);
  const reason = 'Windows backend interoperability test';
  customer = await admin('/customers', 'POST', { reference: `windows-lab-${randomUUID()}`, email: null, reason }, 201);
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

  const changeGrant = state => admin(`/licenses/${license.id}/grants/${windows}`, 'PATCH', {
    ...grant, state, expected_revision: license.revision, reason,
  });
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
  }
} finally {
  try {
    if (environment === 'prod' && license) {
      await admin('/licenses/' + license.id + '/grants/' + windows, 'PATCH', {
        ...grant, state: 'revoked', expected_revision: license.revision, reason: 'Close production interoperability test',
      });
      pass('production test grant revoked');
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
