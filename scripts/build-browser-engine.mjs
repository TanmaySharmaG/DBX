import { spawnSync } from 'node:child_process';
import { mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { createHash } from 'node:crypto';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
mkdirSync(path.join(root, 'public/wasm'), { recursive: true });
const args = ['-std=c++17', '-O2', '-fexceptions', 'engine/browser.cpp', '--no-entry', '-sMODULARIZE=1', '-sEXPORT_ES6=1', '-sALLOW_MEMORY_GROWTH=1', '-sENVIRONMENT=web,worker,node', '-sEXPORTED_RUNTIME_METHODS=ccall,FS', '-sEXPORTED_FUNCTIONS=_dbx_init,_dbx_request', '-sDISABLE_EXCEPTION_CATCHING=0', '-o', 'public/wasm/dbx-engine.mjs'];
const result = process.env.EMXX
  ? spawnSync(process.env.EMXX, args, { cwd: root, stdio: 'inherit', shell: process.platform === 'win32' })
  : spawnSync('docker', ['run', '--rm', '-v', `${root}:/src`, '-w', '/src', 'emscripten/emsdk:7.0.3', 'em++', ...args], { stdio: 'inherit' });
if (result.status !== 0) { console.error(result.error?.message || 'Browser engine compilation failed. Start Docker or set EMXX.'); process.exit(result.status || 1); }
const sources = ['engine/browser.cpp', 'engine/main.cpp', 'engine/structures.hpp', 'engine/vendor/json.hpp', 'scripts/build-browser-engine.mjs'];
const hash = createHash('sha256'); for (const source of sources) hash.update(readFileSync(path.join(root, source), 'utf8').replaceAll('\r\n', '\n'));
writeFileSync(path.join(root, 'public/wasm/build.json'), JSON.stringify({ compiler: 'Emscripten 7.0.3', sourceSha256: hash.digest('hex'), sources }, null, 2) + '\n');
