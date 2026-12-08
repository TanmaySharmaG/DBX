# Share DBX with a Vercel link

Live website: **https://dbx-seven.vercel.app/**. Send this production URL on WhatsApp.

Vercel hosts the browser version. The same C++ SQL engine and seven structures are compiled with Emscripten to WebAssembly. Each visitor runs their own engine in a Web Worker and saves records, history and benchmarks in IndexedDB on their own device. No backend or password is required. Your existing local `data/` is never uploaded.

New visitors start with 24 sample Students records. Changes survive refreshes in the same browser on the same website origin. They do not sync between people, devices, browsers or different deployment URLs. Clearing site storage, private browsing and browser storage eviction can remove the data. Export tables when you want to keep a copy. Only one DBX tab can own a browser workspace at a time; close it before opening another.

The browser snapshot limit is 10 MB. Browser benchmarks use 1K, 10K and 50K records in a separate, cancellable worker, and report the timings measured on the visitor's device. Process memory metrics are unavailable in browsers.

## Deploy

1. Push these changes to the DBX GitHub repository.
2. In Vercel, import that repository into your Hobby workspace.
3. Keep the Vite preset and root directory `./`. The checked-in `vercel.json` sets `npm run build:browser` and output `dist`.
4. Deploy, open the production URL and send that URL on WhatsApp. Your laptop can be off.

Do not use `npm run build` as the Vercel build command: that is the original native/server build. No environment variables or database add-ons are needed for this browser version.

## Build and verify

```powershell
npm.cmd ci
npm.cmd run build:browser
npm.cmd run test:wasm
npm.cmd exec vite preview -- --port 4173
```

The compiled assets in `public/wasm/` are checked in so Vercel does not need a C++ compiler or Docker. `build:browser` verifies their source fingerprint. After changing the C++ engine, rebuild them with Docker running:

```powershell
npm.cmd run build:wasm
```

This uses the official `emscripten/emsdk:7.0.3` image. Alternatively set `EMXX` to an installed Emscripten `em++` command. Commit the regenerated assets along with the source change.

The original local/server version remains available through `npm.cmd run build` and `npm.cmd start`. Railway deployment continues to use the root Dockerfile and its separate persistent server database.
