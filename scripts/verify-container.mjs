// Runs only on request. Uses a disposable fixture password and a dedicated
// labelled Docker volume; it never reads or uploads the user's local data/.
import assert from 'node:assert/strict';
import http from 'node:http';
import net from 'node:net';
import { spawnSync } from 'node:child_process';

const image = 'dbx-railway:verify';
const name = `dbx-qa-${process.pid}-${Date.now()}`;
const volume = `${name}-data`;
const fixturePassword = 'disposable-container-test-12345';
const publicHost = 'dbx-test.up.railway.app';
function docker(args, inherit = false) {
  const result = spawnSync('docker', args, { encoding: 'utf8', windowsHide: true, stdio: inherit ? 'inherit' : 'pipe' });
  if (result.error || result.status !== 0) throw new Error(result.error?.message || result.stderr || `Docker command failed (${result.status}).`);
  return result.stdout?.trim() || '';
}
const server = net.createServer();
await new Promise(resolve => server.listen(0, '127.0.0.1', resolve));
const port = server.address().port;
await new Promise(resolve => server.close(resolve));
let createdVolume = false;
function request(route, { input, authenticated = true, headers = {} } = {}) {
  return new Promise((resolve, reject) => {
    const body = input === undefined ? undefined : JSON.stringify(input);
    const req = http.request({ hostname: '127.0.0.1', port, path: route, method: body ? 'POST' : 'GET', headers: { Host: publicHost, 'X-Forwarded-Proto': 'https', ...(authenticated ? { Authorization: 'Basic ' + Buffer.from(`dbx:${fixturePassword}`).toString('base64') } : {}), ...(body ? { 'Content-Type': 'application/json', 'Content-Length': Buffer.byteLength(body) } : {}), ...headers } }, response => { let text = ''; response.on('data', data => text += data); response.on('end', () => resolve({ status: response.statusCode, headers: response.headers, text, data: response.headers['content-type']?.includes('application/json') ? JSON.parse(text) : null })); });
    req.setTimeout(3000, () => req.destroy(new Error('Container request timed out.'))); req.on('error', reject); req.end(body);
  });
}
async function start() {
  docker(['run', '-d', '--name', name, '--label', 'dbx.qa=railway-verification', '-p', `127.0.0.1:${port}:8099`, '-e', 'PORT=8099', '-e', `DBX_AUTH_PASSWORD=${fixturePassword}`, '-e', `RAILWAY_PUBLIC_DOMAIN=${publicHost}`, '-v', `${volume}:/data`, image]);
  for (let attempt = 0; attempt < 100; attempt++) {
    try { const health = await request('/api/health', { authenticated: false, headers: { Host: 'healthcheck.railway.app' } }); if (health.status === 200 && health.data.ok) return; } catch {}
    await new Promise(resolve => setTimeout(resolve, 200));
  }
  throw new Error('Container did not become healthy. ' + docker(['logs', name]));
}
try {
  console.log('Building the Linux deployment image…');
  docker(['build', '-t', image, '.'], true);
  docker(['volume', 'create', '--label', 'dbx.qa=railway-verification', volume]); createdVolume = true;
  await start();
  assert.equal((await request('/api/overview', { authenticated: false })).status, 401);
  assert.equal((await request('/', { authenticated: false })).status, 401);
  const html = await request('/'); assert.equal(html.status, 200); assert.match(html.text, /DBX/);
  const script = html.text.match(/src="([^"]+\.js)"/)[1]; assert.equal((await request(script)).status, 200);
  assert.equal((await request('/api/seed', { input: {}, headers: { Origin: `https://${publicHost}` } })).data.ok, true);
  const result = await request('/api/query', { input: { sql: 'SELECT * FROM Students WHERE ID = 103;' }, headers: { Origin: `https://${publicHost}` } }); assert.equal(result.data.rows[0][1], 'Anika Patel');
  const overview = await request('/api/overview'); assert.equal(overview.data.records, 24); assert.equal(overview.data.deployment.mode, 'hosted'); assert.equal(overview.data.engine, 'DBX C17'); assert.equal(overview.data.memoryBytes, null);
  const uid = docker(['exec', name, 'node', '-p', "require('node:fs').readFileSync('/proc/1/status','utf8').match(/^Uid:\\s+(\\d+)/m)[1]"]); assert.equal(uid, '1000');
  const mapped = await request('/api/browse', { input: { table: 'Students', page: 1 }, headers: { Host: `127.0.0.1:${port}`, Origin: `http://127.0.0.1:${port}` } }); assert.equal(mapped.data.total, 24);
  console.log('Linux C query, protected HTML/assets/API, mapped local origin, dynamic PORT and non-root runtime passed.');
  docker(['rm', '-f', name]);
  await start();
  assert.equal((await request('/api/overview')).data.records, 24);
  assert.equal((await request('/api/history')).data.history.length, 1);
  console.log('A new container recovered records and query history from the persistent volume.');
  const noPassword = spawnSync('docker', ['run', '--rm', image], { encoding: 'utf8', windowsHide: true }); assert.notEqual(noPassword.status, 0); assert.match(noPassword.stderr, /DBX_AUTH_PASSWORD/);
  const outside = spawnSync('docker', ['run', '--rm', '-e', 'DBX_DATA_DIR=/data/../outside', image], { encoding: 'utf8', windowsHide: true }); assert.notEqual(outside.status, 0); assert.match(outside.stderr, /must be \/data/);
  console.log('Missing-password startup and invalid volume-path startup were safely rejected. Container verification passed.');
} finally {
  spawnSync('docker', ['rm', '-f', name], { windowsHide: true, stdio: 'ignore' });
  if (createdVolume) spawnSync('docker', ['volume', 'rm', volume], { windowsHide: true, stdio: 'ignore' });
}
