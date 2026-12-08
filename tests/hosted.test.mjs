import { test } from 'node:test';
import assert from 'node:assert/strict';
import http from 'node:http';
import { spawn } from 'node:child_process';
import { mkdtemp, rm } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { once } from 'node:events';

test('hosted HTTP service: health, auth, proxy host/origin, TLS redirect and persisted C++ queries', async () => {
  const directory = await mkdtemp(path.join(os.tmpdir(), 'dbx-hosted-'));
  const port = 32172, password = 'fixture-only-password-12345';
  const publicHost = 'dbx-test.up.railway.app';
  let server;
  async function start() {
    server = spawn(process.execPath, ['server/index.mjs'], { windowsHide: true, env: { ...process.env, PORT: String(port), DBX_HOST: '0.0.0.0', DBX_DATA_DIR: directory, RAILWAY_PUBLIC_DOMAIN: publicHost, DBX_PUBLIC_URL: '', DBX_AUTH_USER: 'dbx', DBX_AUTH_PASSWORD: password }, stdio: ['ignore', 'pipe', 'pipe'] });
    await new Promise((resolve, reject) => { const timer = setTimeout(() => reject(new Error('Hosted test startup timed out.')), 10000); server.stdout.on('data', data => { if (data.toString().includes('DBX API')) { clearTimeout(timer); resolve(); } }); server.once('exit', code => { clearTimeout(timer); reject(new Error(`Hosted server exited ${code}`)); }); });
  }
  async function stop() { if (server.exitCode !== null) return; const done = once(server, 'exit'); server.kill(); await done; }
  function request(route, { input, credentials = true, headers = {} } = {}) {
    return new Promise((resolve, reject) => {
      const body = input === undefined ? undefined : JSON.stringify(input);
      const req = http.request({ hostname: '127.0.0.1', port, path: route, method: body === undefined ? 'GET' : 'POST', headers: { Host: publicHost, 'X-Forwarded-Proto': 'https', ...(credentials ? { Authorization: 'Basic ' + Buffer.from(`dbx:${password}`).toString('base64') } : {}), ...(body ? { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(body) } : {}), ...headers } }, res => { let text = ''; res.on('data', d => text += d); res.on('end', () => resolve({ status: res.statusCode, headers: res.headers, text, data: res.headers['content-type']?.includes('application/json') ? JSON.parse(text) : null })); });
      req.on('error', reject); req.end(body);
    });
  }
  try {
    await start();
    const health = await request('/api/health', { credentials: false, headers: { Host: 'healthcheck.railway.app' } }); assert.equal(health.status, 200); assert.deepEqual(health.data, { ok: true });
    assert.equal((await request('/api/overview', { credentials: false })).status, 401);
    assert.equal((await request('/', { credentials: false })).status, 401);
    assert.equal((await request('/api/seed', { credentials: false, input: {} })).status, 401);
    const redirect = await request('/', { credentials: false, headers: { 'X-Forwarded-Proto': 'http' } }); assert.equal(redirect.status, 308); assert.equal(redirect.headers.location, `https://${publicHost}/`);
    assert.equal((await request('/api/overview', { headers: { Host: 'attacker.example' } })).status, 403);
    assert.equal((await request('/api/query', { input: { sql: 'SELECT * FROM Students;' }, headers: { Origin: 'https://attacker.example' } })).status, 403);
    const seed = await request('/api/seed', { input: {}, headers: { Origin: `https://${publicHost}` } }); assert.equal(seed.data.ok, true);
    const q = await request('/api/query', { input: { sql: 'SELECT * FROM Students WHERE ID = 103;' }, headers: { Origin: `https://${publicHost}` } }); assert.equal(q.data.ok, true); assert.equal(q.data.rows[0][1], 'Anika Patel');
    const overview = await request('/api/overview'); assert.equal(overview.data.deployment.mode, 'hosted'); assert.equal(overview.data.deployment.passwordProtected, true); assert.equal(overview.data.records, 24); assert.equal(overview.text.includes(password), false);
    await stop(); await start(); assert.equal((await request('/api/overview')).data.records, 24);
  } finally { if (server) await stop(); await rm(directory, { recursive: true, force: true }); }
});
