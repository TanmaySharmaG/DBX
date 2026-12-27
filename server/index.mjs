import http from 'node:http';
import { readFile, writeFile, rename, mkdir, stat, mkdtemp, rm } from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import { fileURLToPath } from 'node:url';
import { performance } from 'node:perf_hooks';
import { EngineClient } from './engine.mjs';
import { authorize, checkRequestOrigin, deploymentInfo, readDeploymentConfig } from './security.mjs';

const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const dataDir = path.resolve(process.env.DBX_DATA_DIR || path.join(root, 'data'));
const deployment = readDeploymentConfig();
const port = deployment.port;
await mkdir(dataDir, { recursive: true });
const engine = new EngineClient(root, dataDir);
const historyFile = path.join(dataDir, 'history.json');
const benchmarkFile = path.join(dataDir, 'benchmarks.json');
async function load(file, fallback) { try { return JSON.parse(await readFile(file, 'utf8')); } catch (e) { if (e.code === 'ENOENT') return fallback; throw new Error(`Cannot read ${path.basename(file)}: ${e.message}`); } }
let history = await load(historyFile, []);
let benchmarks = await load(benchmarkFile, []);
if (!Array.isArray(history) || !Array.isArray(benchmarks)) throw new Error('Invalid DBX history or benchmark file. Restore the file before starting.');
// Prior-engine timings cannot be presented as measurements of the C engine.
benchmarks = benchmarks.filter(result => result.benchmarkVersion === 3);
let saveQueue = Promise.resolve();
function atomicSave(file, value) {
  const content = JSON.stringify(value, null, 2);
  const task = saveQueue.catch(() => {}).then(async () => { await writeFile(file + '.tmp', content); await rename(file + '.tmp', file); });
  saveQueue = task;
  return task;
}
const growth = [{ timestamp: new Date().toISOString(), records: (await engine.request({ action: 'stats' })).records }];
let job = { status: 'idle', completed: 0, total: 0, current: null, error: null };
let benchmarkClient = null;
let seedPromise = null;

function json(res, status, data) { res.writeHead(status, { 'Content-Type': 'application/json; charset=utf-8', 'Cache-Control': 'no-store', 'X-Content-Type-Options': 'nosniff' }); res.end(JSON.stringify(data)); }
async function body(req) {
  let length = 0; const chunks = [];
  for await (const chunk of req) { length += chunk.length; if (length > 128 * 1024) throw Object.assign(new Error('Request exceeds 128 KiB.'), { status: 413 }); chunks.push(chunk); }
  try { return JSON.parse(Buffer.concat(chunks).toString('utf8') || '{}'); } catch { throw Object.assign(new Error('Invalid JSON request.'), { status: 400 }); }
}
function bad(message) { throw Object.assign(new Error(message), { status: 400 }); }
async function query(sql, strategy = 'auto') {
  if (typeof sql !== 'string' || !sql.trim() || Buffer.byteLength(sql, 'utf8') > 8191) bad('Enter one SQL statement, up to 8191 bytes.');
  if (!['auto', 'linear', 'skip', 'nested', 'hash'].includes(strategy)) bad('Unknown execution strategy.');
  const start = performance.now();
  const result = await engine.request({ action: 'query', sql, strategy });
  result.roundTripMs = performance.now() - start;
  const entry = { id: crypto.randomUUID(), sql, strategy, timestamp: new Date().toISOString(), ok: result.ok, type: result.type, executionMs: result.executionMs, roundTripMs: result.roundTripMs, accessPath: result.accessPath, cacheStatus: result.cacheStatus, rows: result.rowCount ?? result.affectedRows ?? 0, error: result.error || null };
  history.unshift(entry); history = history.slice(0, 10000);
  try { await atomicSave(historyFile, history); } catch (error) { result.historyWarning = `Query completed, but history could not be saved: ${error.message}`; }
  if (result.ok && result.type !== 'SELECT') { const stats = await engine.request({ action: 'stats' }); growth.push({ timestamp: new Date().toISOString(), records: stats.records }); if (growth.length > 100) growth.shift(); }
  return result;
}
async function runBenchmarks(sizes) {
  const temp = await mkdtemp(path.join(os.tmpdir(), 'dbx-bench-'));
  try {
    benchmarkClient = new EngineClient(root, temp);
    for (const records of sizes) {
      if (job.status === 'cancelled') break;
      job.current = records;
      const result = await benchmarkClient.request({ action: 'benchmark', records }, 180000);
      if (!result.ok) throw new Error(result.error);
      const row = { ...result, timestamp: new Date().toISOString(), platform: `${os.platform()} ${os.arch()}`, cpu: os.cpus()[0]?.model || 'Unknown CPU' };
      benchmarks = benchmarks.filter(b => b.records !== records); benchmarks.push(row); benchmarks.sort((a, b) => a.records - b.records);
      await atomicSave(benchmarkFile, benchmarks); ++job.completed;
    }
    if (job.status !== 'cancelled') job.status = 'complete';
  } catch (e) { if (job.status !== 'cancelled') { job.status = 'error'; job.error = e.message; } }
  finally { benchmarkClient?.close(); benchmarkClient = null; job.current = null; await rm(temp, { recursive: true, force: true }); }
}

const mime = { '.html': 'text/html', '.js': 'text/javascript', '.css': 'text/css', '.svg': 'image/svg+xml', '.json': 'application/json', '.woff2': 'font/woff2', '.png': 'image/png' };
const server = http.createServer(async (req, res) => {
  try {
    const url = new URL(req.url, `http://127.0.0.1:${port}`);
    // Railway probes this path before public-domain setup and without credentials.
    // Expose only readiness, never records, queries, paths or configuration.
    if (req.method === 'GET' && url.pathname === '/api/health') return json(res, engine.alive ? 200 : 503, { ok: engine.alive });
    const request = checkRequestOrigin(req, deployment);
    if (deployment.hosted && !request.local && req.headers['x-forwarded-proto'] !== 'https' && !req.socket.encrypted) {
      res.writeHead(308, { Location: deployment.publicUrl + url.pathname + url.search, 'Cache-Control': 'no-store' }); res.end(); return;
    }
    if (!authorize(req, res, deployment)) return;
    if (url.pathname.startsWith('/api/')) {
      if (req.method === 'GET' && url.pathname === '/api/overview') {
        const stats = await engine.request({ action: 'stats' });
        return json(res, 200, { ...stats, deployment: deploymentInfo(deployment, req.headers.host), historyCount: history.length, historyAverageMs: history.length ? history.reduce((sum, h) => sum + h.executionMs, 0) / history.length : 0, historySuccess: history.filter(h => h.ok).length, history: history.slice(0, 60), growth, uptimeSeconds: process.uptime() });
      }
      if (req.method === 'GET' && url.pathname === '/api/lab/transactions') return json(res,200,await engine.request({action:'transactions'}));
      if (req.method === 'GET' && url.pathname === '/api/lab/storage') return json(res,200,await engine.request({action:'storage'}));
      if (req.method === 'GET' && url.pathname === '/api/tables') return json(res, 200, await engine.request({ action: 'tables' }));
      if (req.method === 'GET' && url.pathname === '/api/history') return json(res, 200, { history });
      if (req.method === 'GET' && url.pathname === '/api/benchmarks') return json(res, 200, { results: benchmarks, job });
      if (req.method === 'POST') {
        if (!req.headers['content-type']?.startsWith('application/json')) return json(res, 415, { error: 'Use application/json.' });
        const input = await body(req);
        if (url.pathname === '/api/query') return json(res, 200, await query(input.sql, input.strategy));
        if (url.pathname === '/api/browse') {
          if (typeof input.table !== 'string' || (input.search && typeof input.search !== 'string')) bad('Invalid browse request.');
          return json(res, 200, await engine.request({ ...input, action: 'browse' }));
        }
        if (url.pathname === '/api/inspect') return json(res, 200, await engine.request({ ...input, action: 'inspect' }));
        const labActions = { '/api/lab/transaction':'transaction', '/api/lab/storage-action':'storage_action', '/api/lab/departments':'seed_departments', '/api/lab/demo':'demo' };
        if (labActions[url.pathname]) return json(res,200,await engine.request({...input,action:labActions[url.pathname]}));
        if (url.pathname === '/api/seed') {
          if (!seedPromise) seedPromise = (async () => {
            const result = await engine.request({ action: 'seed' });
            if (result.ok) { const stats = await engine.request({ action: 'stats' }); growth.push({ timestamp: new Date().toISOString(), records: stats.records }); }
            return result;
          })().finally(() => { seedPromise = null; });
          return json(res, 200, await seedPromise);
        }
        if (url.pathname === '/api/benchmarks/run') {
          if (job.status === 'running' || benchmarkClient) return json(res, 409, { error: 'A benchmark is already running.' });
          const sizes = input.sizes || [1000, 10000, 20000];
          if (!Array.isArray(sizes) || !sizes.length || sizes.length > 5 || sizes.some(n => ![1000,10000,20000].includes(n))) bad('Select supported dataset sizes.');
          job = { status: 'running', completed: 0, total: sizes.length, current: sizes[0], error: null };
          void runBenchmarks([...new Set(sizes)]); return json(res, 202, { job });
        }
        if (url.pathname === '/api/benchmarks/cancel') { if (job.status === 'running') { job.status = 'cancelled'; benchmarkClient?.child.kill(); } return json(res, 200, { job }); }
      }
      return json(res, 404, { error: 'API route not found.' });
    }
    if (req.method !== 'GET' && req.method !== 'HEAD') return json(res, 405, { error: 'Method not allowed.' });
    const dist = path.join(root, 'dist');
    let relative;
    try { relative = decodeURIComponent(url.pathname); } catch { bad('Invalid URL encoding.'); }
    let file = path.resolve(dist, '.' + relative);
    if (!file.startsWith(dist + path.sep) && file !== dist) return json(res, 403, { error: 'Invalid path.' });
    try { if (!(await stat(file)).isFile()) file = path.join(dist, 'index.html'); } catch { file = path.join(dist, 'index.html'); }
    try { const content = await readFile(file); res.writeHead(200, { 'Content-Type': `${mime[path.extname(file)] || 'application/octet-stream'}; charset=utf-8`, 'X-Content-Type-Options': 'nosniff', 'Cache-Control': file.endsWith('index.html') ? 'no-store' : deployment.authDigest ? 'private, max-age=3600' : 'public, max-age=3600', 'Content-Security-Policy': "default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline'; img-src 'self' data:; font-src 'self'; connect-src 'self'; frame-ancestors 'none'; base-uri 'self'" }); res.end(req.method === 'HEAD' ? undefined : content); }
    catch { json(res, 404, { error: 'Frontend not built. Run npm run build, or use npm run dev.' }); }
  } catch (e) { console.error(e.message); if (!res.headersSent) json(res, e.status || 500, { error: e.message }); else res.end(); }
});
server.listen(port, deployment.host, () => console.log(`DBX API & production app: ${deployment.publicUrl || `http://127.0.0.1:${port}`} (${deployment.hosted ? 'hosted, password protected' : 'local'})`));
server.on('error', error => { console.error(error.message); engine.close(); process.exitCode = 1; });
function shutdown() { engine.close(); benchmarkClient?.child.kill(); server.close(() => process.exit()); setTimeout(() => process.exit(), 1500).unref(); }
process.on('SIGINT', shutdown); process.on('SIGTERM', shutdown);
