import { test } from 'node:test';
import assert from 'node:assert/strict';
import { spawn } from 'node:child_process';
import { once } from 'node:events';
import { mkdtemp, rm, readFile } from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';

test('localhost HTTP API: CRUD, security boundaries, durable history, benchmarks, and restart', async t => {
  const dir = await mkdtemp(path.join(os.tmpdir(), 'dbx-api-'));
  const port = 32171; const base = `http://127.0.0.1:${port}`;
  let server;
  async function start() {
    server = spawn(process.execPath, ['server/index.mjs'], { cwd: process.cwd(), env: { ...process.env, DBX_DATA_DIR: dir, PORT: String(port) }, windowsHide: true, stdio: ['ignore','pipe','pipe'] });
    let stderr = ''; server.stderr.on('data', d => { stderr += d; });
    await new Promise((resolve, reject) => { const timer = setTimeout(() => reject(new Error(`API startup timed out: ${stderr}`)), 10000); server.stdout.on('data', d => { if (d.toString().includes('DBX API')) { clearTimeout(timer); resolve(); } }); server.once('exit', code => { clearTimeout(timer); reject(new Error(`API exited ${code}: ${stderr}`)); }); });
  }
  async function stop() { if (server.exitCode !== null) return; const exited = once(server, 'exit'); server.kill(); await exited; }
  async function request(route, input, headers = {}) {
    const response = await fetch(base + '/api/' + route, { method: input === undefined ? 'GET' : 'POST', headers: { ...(input !== undefined ? { 'Content-Type': 'application/json' } : {}), ...headers }, body: input === undefined ? undefined : JSON.stringify(input) });
    return { status: response.status, data: await response.json() };
  }
  try {
    await start();
    await t.test('health and real query end-to-end', async () => {
      assert.equal((await request('health')).data.ok, true);
      assert.equal((await request('seed', {})).data.records, 24);
      assert.equal((await request('seed', {})).data.ok, false);
      const r = await request('query', { sql: 'SELECT * FROM Students WHERE ID = 103;' }); assert.equal(r.data.ok, true); assert.equal(r.data.rows[0][1], 'Anika Patel'); assert.ok(r.data.executionMs >= 0); assert.ok(r.data.roundTripMs >= r.data.executionMs);
      assert.match(r.data.accessPath, /Hash/);
      assert.equal((await request('query', { sql: 'SELECT * FROM Students WHERE ID = 103;' })).data.cacheStatus, 'HIT');
    });
    await t.test('CRUD is persisted and invalidates indexes/cache', async () => {
      assert.equal((await request('query', { sql: "INSERT INTO Students VALUES (9001, 'QA', 'Testing', 75.5, NULL);" })).data.affectedRows, 1);
      assert.equal((await request('query', { sql: 'UPDATE Students SET Marks = 91 WHERE ID = 9001;' })).data.affectedRows, 1);
      const b = await request('browse', { table: 'Students', search: 'QA' }); assert.equal(b.data.rows[0][3], 91);
      assert.equal((await request('query', { sql: 'DELETE FROM Students WHERE ID = 9001;' })).data.affectedRows, 1);
      assert.equal((await request('browse', { table: 'Students', search: 'QA' })).data.total, 0);
      const failed = await request('query', { sql: 'SELECT * FROM Missing;' }); assert.equal(failed.data.ok, false); assert.equal(failed.data.type, 'SELECT');
      const h = (await request('history')).data.history; assert.ok(h.length >= 6); assert.equal(h[0].ok, false); assert.equal(h[0].type, 'SELECT');
    });
    await t.test('reject cross-site requests, invalid content types and invalid bodies', async () => {
      assert.equal((await request('query', { sql: 'SELECT * FROM Students;' }, { Origin: 'https://attacker.example' })).status, 403);
      assert.equal((await request('overview', undefined, { 'Sec-Fetch-Site': 'cross-site' })).status, 403);
      assert.equal((await request('query', { sql: 'SELECT * FROM Students;' }, { 'Content-Type': 'text/plain' })).status, 415);
      assert.equal((await request('query', { sql: '' })).status, 400);
      const malformed = await fetch(base + '/api/query', { method: 'POST', headers: { 'Content-Type': 'application/json' }, body: '{' }); assert.equal(malformed.status, 400);
      assert.equal((await request('not-a-route')).status, 404);
    });
    await t.test('benchmarks produce actual measurements without changing live records', async () => {
      assert.equal((await request('benchmarks/run', { sizes: [1000] })).status, 202);
      let b;
      for (let i = 0; i < 100; i++) { b = (await request('benchmarks')).data; if (b.job.status !== 'running') break; await new Promise(resolve => setTimeout(resolve, 100)); }
      assert.equal(b.job.status, 'complete', b.job.error); assert.equal(b.results.length, 1); const r = b.results[0]; assert.equal(r.records, 1000); assert.ok(r.exact.linear.medianMs > 0); assert.ok(r.exact.hash.medianMs > 0); assert.ok(r.range.bplus.medianMs > 0); assert.ok(r.prefix.trie.medianMs > 0);
      assert.equal((await request('overview')).data.records, 24);
    });
    await t.test('restart retains records, query history and benchmark results', async () => {
      const history = JSON.parse(await readFile(path.join(dir, 'history.json'), 'utf8')); await stop(); await start();
      assert.equal((await request('overview')).data.records, 24); assert.equal((await request('history')).data.history.length, history.length); assert.equal((await request('benchmarks')).data.results[0].records, 1000);
    });
    await t.test('cancelling a benchmark leaves the live engine responsive', async () => {
      assert.equal((await request('benchmarks/run', { sizes: [500000] })).status, 202);
      assert.equal((await request('benchmarks/cancel', {})).data.job.status, 'cancelled');
      assert.equal((await request('query', { sql: 'SELECT COUNT(*) FROM Students;' })).data.rows[0][0], 24);
      assert.equal((await request('health')).data.ok, true);
    });
  } finally { await stop(); await rm(dir, { recursive: true, force: true }); }
});
