# DBX handoff

## Latest scope: C-only native replacement

The user requested all four proposed extensions and insisted that every implementation part be C. `c-only/` is a standalone C17 replacement: engine, indexes, parser, JOIN/optimizer, MVCC transactions, page store, redo WAL, native Win32 interface, portable CLI, tests and the build driver are C. No application source/runtime dependency on C++, React, Node or JavaScript. The existing Vercel website and original local database remain the earlier version, not the C-only submission. See `c-only/README.md` for build/run commands, teacher demonstration and precise limitations.

The new native app is `c-only/build/dbx-gui.exe`; CLI `c-only/build/dbx.exe`. Its data directory is `c-only/data/`. The Windows GUI has been exercised with the sample JOIN (11 rows) and MVCC conflict demo. The engine test suite passes 791 assertions in both the release build and an AddressSanitizer/UndefinedBehaviorSanitizer build. C tests terminate real child processes before/after WAL commit markers and verify recovery. The final validation/package details are recorded in `reports/c-only-validation.txt` when generated.

Important boundaries: snapshot isolation admits write skew; one engine process per directory; indexes are built in memory from MVCC views; fixed pages store serialized version images, not persisted B+ nodes; WAL records are full redo images; the optimizer estimates candidate/JOIN work with a lightweight heuristic and reports excluded preparation costs. These are implemented educational features, not production-database claims. Plain EXPLAIN is rejected; EXPLAIN ANALYZE measures SELECT execution.

## Latest update: Vercel browser version

The user chose option 1: a public Vercel website they can send on WhatsApp, with each visitor’s data saved separately in their browser. The real C++ engine is compiled to WebAssembly (official Emscripten 7.0.3) and runs in a worker. IndexedDB commits rows, history and results together; Web Locks prevent conflicting tabs. New visitors get sample Students data. No existing local records are uploaded. Browser benchmarks run in a second, cancellable worker for 1K/10K/50K records; snapshots are limited to 10 MB. See VERCEL.md.

Validation: 27 automated tests passed, including native/server checks and actual WebAssembly SQL, seven structures, error handling, restore and benchmarks. The production browser build passed. Browser UI checks verified a saved UPDATE after reload, all three benchmark sizes, and safe rejection of a second tab. Deployed successfully to Vercel production: https://dbx-seven.vercel.app/ (project dbx, Tanmay Sharma G’s projects, Hobby). The live C++ WebAssembly query returned the correct Students row; all three browser benchmarks completed and persisted after reload. A separate unauthenticated HTTP check returned 200. No laptop server is required. The Railway account trial had expired; no paid plan was purchased.


## Latest update: Railway preparation

The user subsequently requested the first deployment-preparation step. Added a multi-stage Linux Dockerfile, volume-aware entrypoint, hosted network configuration, password protection, safe healthcheck, domain/origin validation and deployment-aware UI labels. Localhost defaults remain intact. See RAILWAY.md for the current deployment procedure. No cloud service has been created or deployed by this change. The earlier localhost-only milestone below describes the original delivery.

Railway preparation validation: `npm.cmd test` passes 25 tests (21 Node engine/API/security tests, including parent tests, plus 4 UI regression tests). `npm.cmd run build:web` passes. `npm.cmd run test:container` built the Linux image and verified protected HTML/assets/APIs, actual C++ query results, mapped loopback origins, a dynamic internal PORT of 8099, a non-root Node process (UID 1000), and recovery of records/history in a replacement container using the same volume. Missing-password and invalid-volume-path startup were safely rejected. Docker tests used only isolated disposable data and removed their containers/volume afterward. GNU C++ compilation succeeds without the previously observed indentation warnings.

Next action: in GitHub Desktop commit the reviewed changes (for example `Prepare DBX for Railway`) and click Push origin. Then follow RAILWAY.md: add the password variable, attach a /data volume, set /api/health, generate a domain and redeploy. No real credential was written into source, and the existing local database was not uploaded.

## Final scope and status

Completed December 8, 2026 for the December 9 university demonstration. Final target is **localhost only**. The user briefly considered Vercel, then explicitly reverted to localhost. No hosting account or cloud service is required.

Implementation, production build, automated validation and browser checks are complete. No required implementation work remains.

## Start and continue

1. Double-click `Start-DBX.cmd`, or run `npm.cmd start` in this directory.
2. Open http://127.0.0.1:3001. Keep the terminal open; stop with Ctrl+C.
3. If a DBX server is already running, use its URL instead of starting another copy.

Development: stop the production server, run `npm.cmd run dev`, open http://127.0.0.1:5173. Rebuild with `npm.cmd run build`; stop the server before recompiling changed C++ on Windows. `npm.cmd run build:web` builds only the frontend. `npm.cmd test` runs the complete test suite.

See README.md for installation, SQL examples, architecture, backups and troubleshooting.

## Completed features

- All eight sections: Overview, SQL Editor, Tables, Data Structures, Query History, Performance, Storage, Settings.
- React/TypeScript/Vite, custom design system, locally bundled fonts, Lucide, CodeMirror and Recharts. Responsive sidebar/drawer, dark/light themes, reduced motion, command search and preferences.
- Real C++17 typed SQL engine with CREATE TABLE, INSERT, SELECT, UPDATE, DELETE, primary keys, nullable/required columns, projections, COUNT(*), conditions/ranges/prefixes, AND, ordering and pagination.
- Persistent Node-to-C++ JSON-lines bridge; SQL never enters shell commands.
- Atomic JSON snapshots; mutation validation and rollback on persistence failure; corrupt snapshots fail startup without being overwritten.
- Live B+ tree, hash index, trie, Skip List, Bloom filter, LRU result cache and top-K min heap. All seven views inspect real engine state with explicit preview limits.
- Typed table creation, schemas, server-side search/filter/sort/pagination, record CRUD, destructive confirmations, validation and CSV export.
- Persistent history with filters, pagination, details, load-into-editor reruns and export.
- Actual scoped metrics; unavailable disk-page metrics are explicitly unavailable.
- Isolated C++ benchmarks at all five requested sizes with equivalent operations, real hardware/method metadata and JSON export.

## Validation evidence

- `npm.cmd run build`: C++ compilation, TypeScript and Vite production build succeeded.
- `npm.cmd test`: **20 passing tests**, comprising 16 Node engine/API tests (including parent tests) and 4 UI regression tests. No failures.
- Engine checks: typed SQL, duplicate protection, parser errors, nulls, B+ tree splits, index-vs-linear comparisons, real snapshots, cache invalidation, restart persistence and corrupted snapshots.
- API checks: real CRUD, request/origin/content-type restrictions, persistent history, isolated benchmarks and cancellation without stopping the live engine.
- UI regression checks: table schema switching, structure snapshot switching, late lookup responses and modal input focus.
- Production API and HTML returned HTTP 200. `Start-DBX.cmd` successfully started the app.
- Browser checked all eight sections; exact/range/prefix queries and errors; cache HIT details; pagination/filtering; table/record forms, inserts, edits and delete confirmation; saved snippets; keyboard execution; CSV/JSON downloads; history filters; storage; themes/motion; command search; all seven live structure renderers; real cache eviction and top-K changes.
- Desktop and 360px/390px layouts checked. Final stable mobile layout had no document overflow. Final production browser tab had no console errors.
- Final benchmark version 2 measured 1K, 10K, 50K, 100K and 500K datasets. Both linear and indexed range/prefix paths collect matching row references. Results are in `data/benchmarks.json`; delivery snapshot: `reports/benchmark-results.json`.

## Files and current data

- `engine/main.cpp`, `engine/structures.hpp`: SQL, storage, planner, structures.
- `engine/vendor/`: nlohmann/json v3.12.0 and MIT license.
- `server/`: local HTTP API, subprocess bridge, history and benchmark orchestration.
- `src/`, `tests/`: complete dashboard and meaningful regression/integration tests.
- `.tools/`: portable LLVM-MinGW compiler (ignored, system PATH unchanged).
- `build/dbx.exe`, `dist/`: prepared executable and frontend (ignored by Git).
- `data/dbx.json`: 24 sample Students and 3 example Courses, all real persisted records. Temporary QA record 9001 was removed.
- `data/history.json`: actual executions, including intentional failures and the 25-read LRU demonstration.
- `data/benchmarks.json`: actual version-2 results and hardware/method metadata.
- Browser localStorage: SQL draft, snippets, workspace name, theme and motion preference.

## Deliberate limitations

- Educational, single-user, single-process, localhost-only engine; no accounts or cloud deployment.
- Snapshot storage and in-memory indexes; no disk pages, WAL, transactions, joins, ALTER or DROP.
- LRU caches query results, not pages. Session metrics/cache/growth reset on restart; history and benchmark files persist.
- Indexes rebuild after every mutation. SQL ORDER BY sorts; the dedicated top-K view uses the real heap.
- Six-level Skip List and byte-oriented, case-sensitive trie. Full SQL and size limits appear in README.md and Settings.
- Benchmark results are warm in-memory measurements, not full SQL/disk benchmarks. Prefix indexes can be slower for large matching subtrees; the actual result is shown.
- Vite emits a non-failing bundle-size warning (about 1.25 MB minified / 385 KB gzip). Route-level splitting is an optional future improvement.

Back up `data/` with the server stopped. Use `DBX_DATA_DIR` for a separate clean database without deleting current data. Do not run multiple servers against one data directory.

## Runtime at handoff
The owned QA server was stopped after validation. Launch with Start-DBX.cmd or npm.cmd start; no rebuild is required for the prepared files.

