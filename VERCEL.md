# Share DBX with a Vercel link

Live website: **https://dbx-seven.vercel.app/**. Send this URL on WhatsApp; your laptop can be off.

Vercel serves the original React frontend and real **C17** engine compiled to WebAssembly. SQL, indexes, JOINs, transactions, MVCC, WAL and pages run in a worker on each visitor's device. Records/history/benchmarks save separately in IndexedDB. No server database or password is required. Local `data/` is never uploaded.

New visitors get 24 Students records. Existing format 1 databases migrate to C files, retaining the original state as `legacy-v 1-backup` atomically. Incompatible data is preserved and backup download offered. Old benchmarks are discarded to avoid mixing engine measurements.

Data persists on the same browser/origin but does not sync between visitors/devices/browsers/deployment URLs. Clearing site data, private browsing or browser eviction can remove it. Export tables for copies. One tab owns a workspace. Browser files cap at 16 MB; benchmarks use 1 K/10 K/20 K in a cancellable worker. Process memory is unavailable.

## Deploy and rebuild

1. Push to the connected DBX GitHub repository.
2. The existing Vercel project builds automatically. For a new import, use Vite and root `./`.
3. `vercel.json` selects `npm run build:browser` and output `dist`. No environment variables needed.
4. Verify production and share its URL.

```powershell
npm.cmd ci
npm.cmd test
npm.cmd run build:browser
npm.cmd exec vite preview -- --port 4173
```

Checked-in `public/wasm/` assets let Vercel build without a C compiler. The manifest verifies their C fingerprint. After source/build-script edits, run `npm.cmd run build:wasm` with Docker running. This uses official `emscripten/emsdk:7.0.3` and C17 `emcc`. Alternatively set `EMCC`. Commit source and generated assets together.

`npm.cmd run build` / `npm.cmd start` remain native/server mode. Railway uses Docker and a separate persistent database; see [RAILWAY.md](RAILWAY.md).
