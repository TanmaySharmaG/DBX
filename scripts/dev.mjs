import { spawn } from 'node:child_process';
import { existsSync } from 'node:fs';
if (!existsSync(`build/dbx${process.platform === 'win32' ? '.exe' : ''}`)) {
  const build = spawn(process.execPath, ['scripts/build-engine.mjs'], { stdio: 'inherit' });
  if (await new Promise(resolve => build.on('exit', resolve))) process.exit(1);
}
const children = [spawn(process.execPath, ['server/index.mjs'], { stdio: 'inherit' }), spawn(process.execPath, ['node_modules/vite/bin/vite.js'], { stdio: 'inherit' })];
let stopping = false;
function stop(code = 0) { if (stopping) return; stopping = true; for (const child of children) child.kill(); process.exit(code); }
process.on('SIGINT', () => stop());
process.on('SIGTERM', () => stop());
for (const child of children) child.on('exit', code => stop(code || 0));
