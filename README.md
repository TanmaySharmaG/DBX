# DBX 2.0 — C-only submission

The new [C-only application](c-only/README.md) implements the native Windows interface, SQL engine, cost-based JOIN planning, transactions, MVCC, redo WAL/recovery, fixed-page storage, buffer management, indexes, benchmarks, tests and build driver entirely in C17. Open **`c-only/build/dbx-gui.exe`**. A portable CLI is also provided. This is the current C-only deliverable; the browser/server version documented below is preserved as the earlier project.

# Earlier browser version

For a website link you can send on WhatsApp, deploy the browser version to Vercel. It runs the real C++ engine as WebAssembly and saves each visitor's data separately in their browser. See [VERCEL.md](VERCEL.md). The native/server setup below remains available.

# DBX — Mini Database Management System

A database workbench backed by a real C++17 engine. React displays engine results; it does not simulate SQL execution. It runs on **localhost by default** and is also prepared for **Railway hosting**. Follow [RAILWAY.md](RAILWAY.md) to deploy the complete application from GitHub.

## Run the finished application

On this computer, double-click **`Start-DBX.cmd`**, or run:

```powershell
npm.cmd start
```

Open **http://127.0.0.1:3001**. Keep the terminal open; press Ctrl+C to stop. If the server is already running, simply open the URL. Data survives restarts. No cloud account, API key, or internet connection is needed after setup.

The prepared workspace includes a compiled Windows executable and production frontend in the ignored `build/` and `dist/` folders. Source and `package-lock.json` are included for reproducible rebuilds. Fonts are bundled locally.

## Fresh installation / rebuild

Requires Node.js 22.12+ (Node.js 24 is installed here) and a C++17 compiler. This workspace has a portable LLVM-MinGW compiler under `.tools/`; it does not modify the system PATH. On another machine, install a compiler or set `CXX` to its executable path.

```powershell
npm.cmd ci
npm.cmd run build
npm.cmd start
```

For a custom Windows compiler:

```powershell
$env:CXX = 'C:\path\to\clang++.exe'
npm.cmd run build:engine
```

For development with frontend live reload:

```powershell
npm.cmd run dev
```

Open http://127.0.0.1:5173. Vite proxies `/api` to the backend on port 3001. Stop a production server before starting development so the backend port is available. Stop the running engine before rebuilding changed C++ sources on Windows, which locks running executables. Unchanged engine sources skip recompilation.

## What is implemented

| Section | Working behavior |
| --- | --- |
| Overview | Actual record/table counts, recorded query totals and timing, session cache statistics, snapshot size, latency/access-path/growth charts, measured benchmark preview |
| SQL Editor | CodeMirror syntax highlighting, line numbers, Ctrl/⌘ Enter, typed results, actual timing, cache/access-path details, errors, schema browser, local saved snippets, CSV export |
| Tables | Create typed tables, inspect schemas, server-side search/filter/sort/pagination, insert/edit/delete, current-page CSV export |
| Data Structures | Live C++ snapshots and interactive lookups for B+ Tree, Hash Table, Trie, Skip List, Bloom Filter, LRU cache and Min Heap |
| Query History | Persistent log, successful/failed/type/search filters, pagination, query details, load into editor for rerun, filtered CSV export |
| Performance | Actual session telemetry; isolated benchmarks at 1K, 10K, 50K, 100K and 500K records; equivalent exact/range/prefix comparisons; JSON export |
| Storage | Actual snapshot file size, tables, schema/index inventory, memory and snapshot diagnostics |
| Settings | Workspace name, dark/light theme, reduced motion, connection details, supported SQL reference |

There are no fake measured metrics. Unavailable page metrics are explicitly unavailable. All seven structure views inspect real C++ structures; large previews state their limits.

## Demonstration walkthrough

1. On an empty workspace, choose **Load sample Students table**. This explicitly creates 24 synthetic sample records in the real persisted database; it never overwrites an existing Students table. The current workspace already has this dataset plus a Courses table with three example courses created during browser validation.
2. Execute each query separately:

```sql
SELECT * FROM Students WHERE ID = 103;
SELECT * FROM Students WHERE Marks BETWEEN 70 AND 90;
SELECT * FROM Students WHERE Name STARTS WITH 'An';
SELECT * FROM Students ORDER BY Marks DESC LIMIT 5;
```

3. Repeat a query to observe a real LRU result-cache HIT. Change data to demonstrate cache invalidation.
4. In Data Structures, compare the B+ Tree range lookup and Skip List lookup. Check Bloom membership, inspect hash buckets and trie nodes, and change top-K in the Min Heap view.
5. **Demonstrate eviction** runs 25 read-only SELECTs with unique cache keys. These genuinely fill and evict from the 24-result cache and are recorded in history.
6. In Performance, inspect or rerun the measured benchmark suite. Benchmarks use a separate engine process and synthetic data, leaving your tables untouched. Actual results may show an index slower than a scan for some operations.

## SQL subset

```sql
CREATE TABLE Students (
  ID INT PRIMARY KEY,
  Name TEXT NOT NULL,
  Department TEXT,
  Marks REAL,
  Email TEXT
);

INSERT INTO Students VALUES
  (103, 'Ananya', 'Computer Science', 89, NULL);

INSERT INTO Students (ID, Name) VALUES (104, 'O''Brien');
SELECT Name, Marks FROM Students WHERE Marks >= 70 AND Marks <= 90 ORDER BY Marks DESC LIMIT 25 OFFSET 0;
SELECT COUNT(*) FROM Students;
SELECT * FROM Students WHERE Email IS NULL;
UPDATE Students SET Marks = 95 WHERE ID = 103;
DELETE FROM Students WHERE ID = 103;
```

- One statement per execution; semicolon optional. `--` line comments supported. Escape single quotes as `''`.
- Types: `INT`, `REAL`, `TEXT`. Values must match column types. Integers are limited to JavaScript's safe integer range. Text values may contain up to 4,096 bytes.
- One explicit `PRIMARY KEY` per table, of type INT or TEXT. Other columns may be nullable or `NOT NULL`.
- Conditions: `=`, `!=`, `<>`, `<`, `>`, `<=`, `>=`, `BETWEEN`, `STARTS WITH`, `IS NULL`, `IS NOT NULL`, combined with `AND`.
- Table and column identifiers are case-insensitive. Text values and prefix searches are case-sensitive.
- Single-column ORDER BY, LIMIT and OFFSET; default SELECT limit 1,000, maximum 5,000. Multi-row INSERT allows up to 1,000 rows within a 64-KiB statement.
- Maximum 32 tables, 24 columns per table, 500,000 rows per table.
- No joins, OR, subqueries, GROUP BY, arbitrary aggregates, ALTER, DROP, foreign keys, transactions, accounts, or multi-process database access.

## Architecture and honest limitations

```mermaid
flowchart LR
  UI[React + TypeScript] -->|localhost HTTP /api| API[Node HTTP server]
  API -->|JSON lines over stdin/stdout| CPP[C++17 engine]
  CPP --> IDX[In-memory indexes and LRU result cache]
  CPP --> FILE[Atomic data/dbx.json snapshot]
  API --> LOG[History and benchmark JSON files]
  API --> BENCH[Separate C++ benchmark process]
```

- Custom order-8 B+ tree, character/byte trie, six-level Skip List, Bloom filter, linked-list/hash LRU and top-K min heap; primary-key hashing uses `std::unordered_map`.
- Numeric columns have B+ tree and Skip List indexes. TEXT columns have tries. Primary keys have a hash index and Bloom filter.
- The query planner uses Bloom/hash for primary-key equality, tries for prefixes and B+ trees for numeric comparisons/ranges. The editor can force linear scans or prefer Skip Lists.
- Mutations validate the whole statement, rebuild indexes and atomically replace a complete JSON snapshot. This favors correctness and explainability over high write throughput.
- Storage is snapshot-based: there is no disk-page manager, buffer pool, WAL or transaction system. LRU caches **query results**, not database pages. Disk page reads are therefore unavailable.
- SQL `ORDER BY ... LIMIT` uses sorting. The dedicated Min Heap view actually computes top-K through a min heap; the UI does not claim every ordered SELECT uses the heap.
- Index timing complexity describes index operations. Full SQL execution also filters/materializes results and may sort returned row references.
- Indexes and cache are in memory and reset/rebuild at startup. Cache metrics and engine metrics cover the current engine session. The latest 10,000 query-history entries persist across restarts. Growth charts show observations from the current server session.
- Benchmark medians average 20 operations in each of 7 measured samples after 5 warm-ups. Both linear and indexed range/prefix paths collect matching row references. Reported p95 is the highest sample average (nearest-rank p95 for 7 samples). Index build time is reported separately and excluded from query times. These are warm, in-memory structure measurements, not end-to-end SQL or disk benchmarks.
- Localhost remains the default binding. Hosted mode requires a password, an allowed public HTTPS origin and persistent server storage. Host/origin checks, JSON-only mutation requests, request-size bounds and structured subprocess input also apply. See RAILWAY.md for the shared-workspace authentication model and deployment limits.

## Data and backups

| File | Contents |
| --- | --- |
| `data/dbx.json` | Persisted table schemas and records; format/revision fields |
| `data/history.json` | Latest 10,000 SQL executions, including errors |
| `data/benchmarks.json` | Actual benchmark results and hardware metadata |
| Browser localStorage | Draft SQL, saved query snippets, theme and workspace preferences |

Stop DBX before copying `data/` for a backup. To start a separate clean workspace without deleting existing data, set an alternate directory:

```powershell
$env:DBX_DATA_DIR = 'C:\path\to\another-db'
npm.cmd start
```

Do not point multiple running servers at the same data directory. A malformed snapshot prevents startup rather than silently resetting your database.

## Validation

```powershell
npm.cmd test
npm.cmd run check
```

The meaningful test suite covers typed SQL and statement atomicity, duplicate-key protection, B+ tree splits, range/prefix/Skip List results against independent linear execution, real structure snapshots, cache invalidation, persistence across process restarts, HTTP CRUD, host/origin/content-type restrictions, isolated benchmark results, and frontend regressions found during browser checks.

Browser checks cover the eight sections, real SQL and error paths, table CRUD/forms/filtering/pagination, seven live structure views, actual cache eviction, all five benchmark sizes, exports, appearance preferences and responsive layouts. See `HANDOFF.md` for the final verified state and any limitations.

## Troubleshooting

- **Port 3001 is in use:** an existing DBX server may already be running. Open its URL or stop that terminal before launching another instance.
- **Engine offline:** read the server terminal. Ensure `build/dbx.exe` exists and the `data/` directory is writable. Run the build commands with the server stopped.
- **Compiler missing:** set `CXX` to a C++17 compiler. The `.tools/` compiler is local and ignored by Git.
- **PowerShell blocks npm.ps1:** use `npm.cmd`, as shown above.
- **Changed source not visible:** run `npm.cmd run build:web` for the production frontend and reload the browser. Use `npm.cmd run dev` for live reload.

Third-party JSON parser: nlohmann/json v3.12.0, vendored with its MIT license under `engine/vendor/`. Remaining dependencies and licenses are available in `node_modules/` after installation.
