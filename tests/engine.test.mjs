import { test } from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, readFile, rm, writeFile } from 'node:fs/promises';
import path from 'node:path';
import os from 'node:os';
import { once } from 'node:events';
import { EngineClient } from '../server/engine.mjs';
const root = process.cwd();
test('real C engine: SQL, all indexes, cache invalidation, atomic errors, and restart persistence', async t => {
  const dir = await mkdtemp(path.join(os.tmpdir(), 'dbx-test-'));
  let client = new EngineClient(root, dir);
  const send = payload => client.request(payload);
  const q = (sql, strategy = 'auto') => send({ action: 'query', sql, strategy });
  const good = async (sql, strategy) => { const r = await q(sql, strategy); assert.equal(r.ok, true, r.error); return r; };
  const bad = async sql => { const r = await q(sql); assert.equal(r.ok, false, sql); assert.ok(r.error); return r; };
  async function stop() { const exited = once(client.child, 'exit'); client.close(); await exited; }
  try {
    await t.test('typed schema and inserts', async () => {
      await good('CREATE TABLE Scores (ID INT PRIMARY KEY, Name TEXT NOT NULL, Marks REAL, Note TEXT);');
      const rows = Array.from({ length: 500 }, (_, i) => { const id = (i * 127) % 500; return `(${id}, '${id % 4 === 0 ? 'An' : 'Student'}${id}', ${(id % 101) - 10.5}, ${id % 3 === 0 ? 'NULL' : "'note'"})`; });
      for(let i=0;i<rows.length;i+=100) await good(`INSERT INTO Scores VALUES ${rows.slice(i,i+100).join(',')};`);
      assert.equal((await good('SELECT COUNT(*) FROM Scores;')).rows[0][0], 500);
      await bad("INSERT INTO Scores VALUES (0, 'duplicate', 1, NULL);");
      await bad("INSERT INTO Scores VALUES (999, 42, 1, NULL);");
      await bad("INSERT INTO Scores VALUES (999, NULL, 1, NULL);");
      await bad("INSERT INTO Scores VALUES (9007199254740992, 'bad', 1, NULL);");
      await good("INSERT INTO Scores (ID, Name) VALUES (999, 'O''Brien -- test');");
      assert.equal((await good('SELECT * FROM Scores WHERE ID = 999;')).rows[0][1], "O'Brien -- test");
    });
    await t.test('B+ tree range and skip list match independent linear execution after many splits', async () => {
      for (const predicate of ['Marks BETWEEN 12 AND 60', 'Marks = 10.5', 'Marks > 50.5', 'Marks < -2', 'ID BETWEEN 40 AND 400', 'Marks BETWEEN 90 AND 2', "Name STARTS WITH 'An'", 'Marks IS NULL', 'Note IS NOT NULL', 'Marks >= 0 AND Marks <= 25']) {
        const sql = `SELECT * FROM Scores WHERE ${predicate} ORDER BY ID;`;
        const linear = await good(sql, 'linear'), indexed = await good(sql);
        assert.deepEqual(indexed.rows, linear.rows, predicate);
        const skip = await good(sql, 'skip'); assert.deepEqual(skip.rows, linear.rows, `skip: ${predicate}`);
      }
    });
    await t.test('real hash/Bloom, prefix trie, top-k heap and snapshots', async () => {
      const r = await good('SELECT * FROM Scores WHERE ID = 103;'); assert.match(r.accessPath, /Hash/); assert.equal(r.rows[0][0], 103);
      const absent = await good('SELECT * FROM Scores WHERE ID = 123456;'); assert.equal(absent.rows.length, 0);
      const trie = await good("SELECT * FROM Scores WHERE Name STARTS WITH 'An';"); assert.match(trie.accessPath, /Trie/); assert.equal(trie.rows.length, 125);
      for (const structure of ['bplus','skip','trie','hash','bloom','lru','heap']) { const snap = await send({ action: 'inspect', table: 'Scores', column: structure === 'trie' ? 'Name' : 'Marks', structure, input: '103' }); assert.notEqual(snap.ok, false, JSON.stringify(snap)); }
      const h = await send({ action: 'inspect', table: 'Scores', column: 'Marks', structure: 'heap', k: 5 });
      const sorted = await good('SELECT * FROM Scores WHERE Marks IS NOT NULL ORDER BY Marks DESC LIMIT 5;'); assert.deepEqual(h.top.map(x => x.key), sorted.rows.map(x => x[2]));
    });
    await t.test('cache invalidates after update; duplicate update is atomic', async () => {
      const sql = 'SELECT * FROM Scores WHERE ID = 103;'; await good(sql); assert.equal((await good(sql)).cacheStatus, 'HIT');
      await good("UPDATE Scores SET Name = 'An updated', Marks = 99 WHERE ID = 103;"); const fresh = await good(sql); assert.equal(fresh.cacheStatus, 'MISS'); assert.equal(fresh.rows[0][1], 'An updated');
      await bad('UPDATE Scores SET ID = 1 WHERE ID = 103;'); assert.equal((await good(sql)).rows[0][0], 103);
      await bad("INSERT INTO Scores VALUES (2000, 'ok', 2, NULL), (1, 'dup', 2, NULL);"); assert.equal((await good('SELECT * FROM Scores WHERE ID = 2000;')).rows.length, 0);
      await bad('DELETE FROM Scores WHERE ID = 1; SELECT * FROM Scores;'); assert.equal((await good('SELECT * FROM Scores WHERE ID = 1;')).rows.length, 1);
    });
    await t.test('pagination, filters, nulls, projections and parser errors', async () => {
      const b = await send({ action: 'browse', table: 'Scores', page: 2, pageSize: 10, sort: 'ID', direction: 'asc', filterColumn: 'Marks', filterOp: '>=', filterValue: '50' }); assert.equal(b.rows.length, 10); assert.ok(b.rows.every(r => r[2] >= 50));
      const r = await good('SELECT Name, ID FROM Scores ORDER BY ID LIMIT 5 OFFSET 10;'); assert.equal(r.rows[0][1], 10); assert.equal(r.columns[0].name, 'Name');
      await bad("SELECT * FROM Scores WHERE Name = 'unclosed;"); await bad('SELECT * FROM Scores WHERE Missing = 3;'); await bad('SELECT * FROM Scores LIMIT -1;'); await bad("SELECT * FROM Scores WHERE Marks = 'bad';");
      await good('DELETE FROM Scores WHERE ID BETWEEN 0 AND 9;'); assert.equal((await good('SELECT COUNT(*) FROM Scores;')).rows[0][0], 491);
    });
    await t.test('persisted snapshot survives a fresh process and rebuilds indexes', async () => {
      assert.equal((await send({ action:'storage_action', operation:'checkpoint' })).ok,true); const pages=await readFile(path.join(dir,'dbx.pages')); assert.equal(pages.length%4096,0); assert.ok(pages.length>0);
      await stop(); client = new EngineClient(root, dir);
      const r = await good('SELECT * FROM Scores WHERE ID = 103;'); assert.equal(r.rows[0][1], 'An updated'); assert.match(r.accessPath, /Hash/);
      const stats = await send({ action: 'stats' }); assert.equal(stats.records, 491); assert.equal(stats.snapshotReads, 1); assert.ok(stats.pageReads > 0);
    });
    await t.test('TEXT primary keys and case-insensitive identifiers', async () => {
      await good('CREATE TABLE Courses (Code TEXT PRIMARY KEY, Credits INT);'); await good("INSERT INTO courses VALUES ('CS101', 4);");
      assert.equal((await good("SELECT credits FROM COURSES WHERE code = 'CS101';")).rows[0][0], 4);
      await bad("INSERT INTO Courses VALUES ('CS101', 3);");
    });
  } finally { if (client.alive) await stop(); await rm(dir, { recursive: true, force: true }); }
});

test('malformed snapshot fails without overwriting persisted data', async () => {
  const dir = await mkdtemp(path.join(os.tmpdir(), 'dbx-corrupt-'));
  const file = path.join(dir, 'dbx.json');
  const text = JSON.stringify({ format: 1, tables: [{ name: 'Broken', columns: [], rows: [] }] });
  await writeFile(file, text);
  const client = new EngineClient(root, dir);
  try { await assert.rejects(client.request({ action: 'stats' }), /Invalid column catalog/); assert.equal(await readFile(file, 'utf8'), text); }
  finally { if (client.alive) client.close(); await rm(dir, { recursive: true, force: true }); }
});
