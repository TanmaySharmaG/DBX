import test from 'node:test';
import assert from 'node:assert/strict';
import { mkdtemp, rm } from 'node:fs/promises';
import os from 'node:os';
import path from 'node:path';
import { once } from 'node:events';
import createEngine from '../public/wasm/dbx-engine.mjs';
import { EngineClient } from '../server/engine.mjs';

async function wasm() { const module=await createEngine(); module.FS.mkdir('/data'); assert.equal(JSON.parse(module.ccall('dbx_init','string',[],[])).ok,true); return { module, call: request=>JSON.parse(module.ccall('dbx_request','string',['string'],[JSON.stringify(request)])) }; }
const join = 'SELECT s.Name, d.DepartmentName FROM Students s JOIN Departments d ON s.Department = d.DepartmentName WHERE s.Marks >= 80 ORDER BY s.ID;';
async function advanced(call) {
  assert.equal((await call({action:'seed'})).ok,true);
  assert.equal((await call({action:'seed_departments'})).ok,true);
  const nested=await call({action:'query',sql:join,strategy:'nested'}), hash=await call({action:'query',sql:join,strategy:'hash'});
  assert.equal(nested.ok,true,nested.error); assert.deepEqual(hash.rows,nested.rows); assert.equal(hash.rowCount,11); assert.ok(hash.plan.comparisons<nested.plan.comparisons);
  const a=await call({action:'transaction',operation:'begin'}), first=a.selected;
  const b=await call({action:'transaction',operation:'begin'}), second=b.selected;
  assert.notEqual(first,second);
  assert.equal((await call({action:'query',sql:'UPDATE Students SET Marks=99 WHERE ID=103;'})).ok,true);
  assert.equal((await call({action:'transaction',operation:'commit'})).ok,true);
  assert.equal((await call({action:'transaction',operation:'use',transactionId:first})).selected,first);
  assert.equal((await call({action:'query',sql:'SELECT Marks FROM Students WHERE ID=103;'})).rows[0][0],76);
  assert.equal((await call({action:'query',sql:'UPDATE Students SET Marks=88 WHERE ID=103;'})).ok,true);
  const conflict=await call({action:'transaction',operation:'commit'}); assert.equal(conflict.ok,false); assert.match(conflict.error,/conflict/);
  assert.equal((await call({action:'transaction',operation:'rollback'})).ok,true);
  assert.equal((await call({action:'storage_action',operation:'checkpoint'})).ok,true);
  const storage=await call({action:'storage_action',operation:'read',page:0}); assert.equal(storage.ok,true); const hits=storage.hits;
  assert.ok((await call({action:'storage_action',operation:'read',page:0})).hits>hits);
  assert.ok((await call({action:'transactions'})).versions.some(v=>v.dead>0));
  for(const structure of ['bplus','trie','skip','hash','bloom','heap','lru']) assert.notEqual((await call({action:'inspect',table:'Students',column:structure==='trie'?'Name':'Marks',structure})).ok,false);
  const before=await call({action:'browse',table:'Students'});
  for(const name of ['recovery','mvcc','pages','joins']) {const report=await call({action:'demo',name});assert.equal(report.ok,true,report.error);assert.ok(report.report.length>200);assert.deepEqual((await call({action:'browse',table:'Students'})).rows,before.rows);}
}
test('C WebAssembly exposes advanced operators and actual index/buffer state',async()=>{const{call}=await wasm();await advanced(call);});
test('native C transport exposes the same behavior as WebAssembly',async()=>{const dir=await mkdtemp(path.join(os.tmpdir(),'dbx-c-web-'));const client=new EngineClient(process.cwd(),dir);try{await advanced(input=>client.request(input));}finally{const exit=once(client.child,'exit');client.close();await exit;await rm(dir,{recursive:true,force:true});}});
test('C migration imports original schema/records and rejects oversized text without partial publication',async()=>{
  const{call,module}=await wasm();const source={format:1,revision:12,tables:[{name:'Legacy',columns:[{name:'ID',type:'INT',primary:true,notNull:true},{name:'Name',type:'TEXT'}],rows:[[1,"O'Brien 🌱"],[2,'Original data']]}]};
  const imported=call({action:'import',snapshot:source});assert.equal(imported.ok,true,imported.error);assert.equal(call({action:'query',sql:'SELECT Name FROM Legacy WHERE ID=1;'}).rows[0][0],"O'Brien 🌱");
  const second=await wasm();source.tables[0].rows[0][1]='x'.repeat(192);assert.equal(second.call({action:'import',snapshot:source}).ok,false);assert.equal(second.call({action:'stats'}).records,0);assert.equal(second.call({action:'stats'}).tableCount,0);
  const file=module.FS.readFile('/data/dbx.wal');const restarted=await createEngine();restarted.FS.mkdir('/data');restarted.FS.writeFile('/data/dbx.wal',file);assert.equal(JSON.parse(restarted.ccall('dbx_init','string',[],[])).ok,true);
  assert.equal(JSON.parse(restarted.ccall('dbx_request','string',['string'],[JSON.stringify({action:'query',sql:'SELECT COUNT(*) FROM Legacy;'})])).rows[0][0],2);
});
test('C JSON adapter handles malformed boundary inputs safely',async()=>{const{module}=await wasm();for(const raw of ['{','{"a"','{"a":','{"a":"\\','{"a":1,','[1,','{"action":"stats","action":"seed"}','{"x":"\\uD800"}','{"x":01}','{"x":1e}']){const result=JSON.parse(module.ccall('dbx_request','string',['string'],[raw]));assert.equal(result.ok,false,raw);assert.ok(result.error);} });
