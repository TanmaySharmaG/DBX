import test from 'node:test';
import assert from 'node:assert/strict';
import createEngine from '../public/wasm/dbx-engine.mjs';

async function start(files) {
  const module = await createEngine(); module.FS.mkdir('/data');
  if (files) for (const [name, bytes] of Object.entries(files)) module.FS.writeFile('/data/' + name, bytes);
  const init = JSON.parse(module.ccall('dbx_init', 'string', [], [])); assert.equal(init.ok, true, init.error);
  return { module, request: input => JSON.parse(module.ccall('dbx_request', 'string', ['string'], [JSON.stringify(input)])) };
}
test('browser engine executes real SQL, indexes, errors and restores the snapshot', async () => {
  const { module, request } = await start();
  assert.equal(request({ action: 'seed' }).records, 24);
  const exact = request({ action: 'query', sql: 'SELECT * FROM Students WHERE ID = 103;' });
  assert.equal(exact.ok, true); assert.equal(exact.rows[0][1], 'Anika Patel'); assert.match(exact.accessPath, /Hash/);
  assert.equal(request({ action: 'query', sql: 'SELECT * FROM Students WHERE ID = 103;' }).cacheStatus, 'HIT');
  for (const structure of ['bplus','skip','heap','hash','bloom','trie','lru']) {
    const result = request({ action: 'inspect', table: 'Students', structure, column: structure === 'trie' ? 'Name' : 'ID' });
    assert.notEqual(result.ok, false, JSON.stringify(result));
  }
  assert.equal(request({ action: 'query', sql: "UPDATE Students SET Name = 'Browser Friend' WHERE ID = 103;" }).ok, true);
  assert.equal(request({ action: 'query', sql: "INSERT INTO Students VALUES (103, 'Duplicate', 'CS', 95, NULL);" }).ok, false);
  const files = { 'dbx.wal': module.FS.readFile('/data/dbx.wal') };
  const restored = await start(files);
  assert.equal(restored.request({ action: 'query', sql: 'SELECT Name FROM Students WHERE ID = 103;' }).rows[0][0], 'Browser Friend');
  assert.equal(restored.request({ action: 'browse', table: 'Students', search: 'Browser Friend' }).total, 1);
  assert.equal(restored.request({ action: 'query', sql: 'DELETE FROM Students WHERE ID = 103;' }).affectedRows, 1);
  // A new visitor starts separately, with no private records from this instance.
  const fresh = await start(); assert.equal(fresh.request({ action: 'stats' }).records, 0);
});
test('browser C benchmark reports actual measurements without altering the workspace', async () => {
  const { request } = await start(); request({ action: 'seed' });
  const result = request({ action: 'benchmark', records: 1000 });
  assert.equal(result.ok, true); assert.equal(result.records, 1000);
  assert.ok(result.exact.hash.medianMs >= 0); assert.equal(result.prefix.trie.samples, 7);
  assert.equal(request({ action: 'stats' }).records, 24);
});
