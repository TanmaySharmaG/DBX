import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
mkdirSync(path.join(root, 'public/wasm'), { recursive: true });
const sourceNames = ['c-only/core.c', 'c-only/storage.c', 'c-only/indexes.c', 'c-only/sql.c', 'c-only/inspect.c', 'c-only/demo.c', 'engine/json.c', 'engine/bridge.c'];
const args = ['-std=c17', '-DDBX_WEB', '-O2', ...sourceNames, '--no-entry', '-sMODULARIZE=1', '-sEXPORT_ES6=1', '-sALLOW_MEMORY_GROWTH=1', '-sSTACK_SIZE=2097152', '-sSTACK_OVERFLOW_CHECK=2', '-sENVIRONMENT=web,worker,node', '-sEXPORTED_RUNTIME_METHODS=ccall,FS', '-sEXPORTED_FUNCTIONS=_dbx_init,_dbx_request', '-o', 'public/wasm/dbx-engine.mjs'];
const result = process.env.EMCC
  ? spawnSync(process.env.EMCC, args, { cwd: root, stdio: 'inherit', shell: process.platform === 'win32' })
  : spawnSync('docker', ['run', '--rm', '-v', `${root}:/src`, '-w', '/src', 'emscripten/emsdk:7.0.3', 'emcc', ...args], { stdio: 'inherit' });
if (result.status !== 0) { console.error(result.error?.message || 'Browser engine compilation failed. Start Docker or set EMCC.'); process.exit(result.status || 1); }
const sources = [...sourceNames, 'c-only/dbx.h', 'engine/json.h', 'scripts/build-browser-engine.mjs'];
const hash = createHash('sha256'); for (const source of sources) hash.update(readFileSync(path.join(root, source), 'utf8').replaceAll('\r\n', '\n'));
writeFileSync(path.join(root, 'public/wasm/build.json'), JSON.stringify({ compiler: 'Emscripten 7.0.3 / C17', language: 'C', sourceSha256: hash.digest('hex'), sources }, null, 2) + '\n');
