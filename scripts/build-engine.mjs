import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readdirSync, statSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const windows = process.platform === 'win32';
const portable = existsSync(path.join(root, '.tools')) ? readdirSync(path.join(root, '.tools')).find(n => n.startsWith('llvm-mingw-') && !n.endsWith('.zip')) : null;
const compiler = process.env.CXX || (portable ? path.join(root, '.tools', portable, 'bin', 'clang++.exe') : 'g++');
const target = path.join(root, 'build', windows ? 'dbx.exe' : 'dbx');
const sources = ['engine/main.cpp', 'engine/structures.hpp', 'engine/vendor/json.hpp', 'scripts/build-engine.mjs'].map(p => path.join(root, p));
if (existsSync(target) && sources.every(source => statSync(source).mtimeMs <= statSync(target).mtimeMs)) {
  console.log('DBX engine is up to date.');
  process.exit(0);
}
mkdirSync(path.join(root, 'build'), { recursive: true });
const result = spawnSync(compiler, ['-std=c++17', '-O2', '-Wall', '-Wextra', ...(windows ? ['-static'] : []), path.join(root, 'engine/main.cpp'), '-o', target], { stdio: 'inherit', cwd: root });
if (result.error) console.error('C++ compiler unavailable. Set CXX to a C++17 compiler path.', result.error.message);
process.exit(result.status ?? 1);
