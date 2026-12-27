import { createHash } from 'node:crypto';
import { readFileSync, existsSync } from 'node:fs';
const manifest = JSON.parse(readFileSync(new URL('../public/wasm/build.json', import.meta.url)));
const hash = createHash('sha256');
for (const source of manifest.sources) hash.update(readFileSync(new URL('../' + source, import.meta.url), 'utf8').replaceAll('\r\n', '\n'));
if (manifest.language !== 'C') throw new Error('The browser must use the C17 engine.');
if (hash.digest('hex') !== manifest.sourceSha256 || !existsSync(new URL('../public/wasm/dbx-engine.wasm', import.meta.url))) {
  throw new Error('Browser engine is missing or out of date. Run npm run build:wasm and commit public/wasm/.');
}
console.log('Verified browser C17 engine source fingerprint.');
