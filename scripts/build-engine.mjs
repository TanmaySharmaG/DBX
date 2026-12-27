import { spawnSync } from 'node:child_process';
import { existsSync, mkdirSync, readdirSync, statSync } from 'node:fs';
import path from 'node:path';
import { fileURLToPath } from 'node:url';
const root = path.resolve(path.dirname(fileURLToPath(import.meta.url)), '..');
const windows = process.platform === 'win32';
const portable = existsSync(path.join(root, '.tools')) ? readdirSync(path.join(root, '.tools')).find(n => n.startsWith('llvm-mingw-') && !n.endsWith('.zip')) : null;
const compiler = process.env.CC || (portable ? path.join(root, '.tools', portable, 'bin', 'clang.exe') : 'gcc');
const target = path.join(root, 'build', windows ? 'dbx.exe' : 'dbx');
const sourceNames = ['c-only/core.c', 'c-only/storage.c', 'c-only/indexes.c', 'c-only/sql.c', 'c-only/inspect.c', 'c-only/demo.c', 'engine/json.c', 'engine/bridge.c'];
const sources = [...sourceNames, 'c-only/dbx.h', 'engine/json.h', 'scripts/build-engine.mjs'].map(p => path.join(root, p));
if (existsSync(target) && sources.every(source => statSync(source).mtimeMs <= statSync(target).mtimeMs)) {
  console.log('DBX C17 engine is up to date.');
  process.exit(0);
}
mkdirSync(path.join(root, 'build'), { recursive: true });
const result = spawnSync(compiler, ['-std=c17', '-DDBX_WEB', '-O2', '-Wall', '-Wextra', ...sourceNames.map(p => path.join(root, p)), '-o', target, ...(!windows ? ['-lm'] : [])], { stdio: 'inherit', cwd: root });
if (result.error) console.error('C compiler unavailable. Set CC to a C17 compiler path.', result.error.message);
process.exit(result.status ?? 1);
