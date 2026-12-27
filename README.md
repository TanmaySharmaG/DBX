# DBX — Database workbench with a C17 engine

Live website: **https://dbx-seven.vercel.app/**. The original React/TypeScript frontend is preserved. SQL parsing, execution, data structures, JOIN planning, transactions, MVCC, WAL recovery and page management are implemented in C17. No C++ is built or executed. Historical sources are archived under `legacy/cpp-engine/`.

The website compiles C to WebAssembly and runs it in a worker. Each visitor has a separate database saved in IndexedDB. The optional local/server version uses the same C through a Node JSON-lines transport. React and Node handle presentation and transport; database algorithms run in C.

## Run locally

On this prepared computer:

```powershell
npm.cmd run build
npm.cmd start
```

Open http://127.0.0.1:3001. Keep the terminal open. `Start-DBX.cmd` also starts the built application. Records live in ignored `data/`. The old `data/dbx.json` imports only into an empty C database, with the original retained.

A fresh build requires Node.js 22.12+ and C17 compiler. Run `npm.cmd ci` first. The build discovers portable LLVM-MinGW in `.tools/`; elsewhere install GCC/Clang or set `CC`. Use `npm.cmd run dev` for live reload on port 5173.

For the Vercel browser build:

```powershell
npm.cmd run build:browser
npm.cmd exec vite preview -- --port 4173
```

See [VERCEL.md](VERCEL.md) for deployment/browser persistence, [RAILWAY.md](RAILWAY.md) for shared hosting.

## Features

| Section | Behavior |
| --- | --- |
| Overview | Actual records, tables, history, latency, access paths and cache counters |
| SQL Editor | Highlighting, keyboard execution, typed results, CSV, strategies and measured plans |
| Tables | Typed schemas, search/filter/sort/pagination, insert/edit/delete and CSV |
| Data Structures | Live C B+ tree, hash chains, trie, skip list, Bloom filter, LRU and top-K heap |
| Advanced Lab: optimizer | INNER equijoin, aliases, predicate pushdown, heuristic plan choice, hash/nested-loop comparison and EXPLAIN ANALYZE |
| Advanced Lab: transactions | Selectable snapshots, own writes, commit/rollback, first-committer-wins and version visibility |
| Advanced Lab: storage | 4096-byte CRC pages, eight-frame LRU read buffer, checkpoint/vacuum, WAL replay and isolated demonstrations |
| Query History | Persistent log, filters, details, rerun and export |
| Performance | Measured isolated 1 K/10 K/20 K benchmarks in a process or cancellable worker |
| Storage and Settings | Actual C files/counters, schemas, SQL reference, theme and preferences |

## Demonstrate the extensions

1. Open **Advanced Lab → Optimizer → Add Departments sample**. This preserves Students records/schema.
2. **Compare JOIN plans** returns the same 11 sample rows through both C algorithms with different work counters.
3. In **Transactions**, begin T1 and read student 103 in SQL Editor. Begin T2, update Marks and commit. Switch to T1: it retains its snapshot. A conflicting T1 write fails at commit; rollback releases it.
4. In **Pages & Recovery**, checkpoint, read page 0 twice and inspect buffer hits. Run isolated demonstrations without modifying your tables.

```sql
SELECT * FROM Students WHERE ID = 103;
SELECT * FROM Students WHERE Marks BETWEEN 70 AND 90;
SELECT * FROM Students WHERE Name STARTS WITH 'An';
SELECT * FROM Students ORDER BY Marks DESC LIMIT 5;
SELECT s.Name, d.DepartmentName, s.Marks
FROM Students s JOIN Departments d ON s.Department = d.DepartmentName
WHERE s.Marks >= 80 ORDER BY s.ID;
```

Execute one statement at a time.

## Architecture and limits

- `c-only/`: shared C17 engine, SQL, indexes, storage, demonstrations and native tests; optional C/Win 32 GUI and CLI. See [its README](c-only/README.md).
- `engine/`: C JSON parser and browser/native adapter.
- `src/`: original React interface, Advanced Lab and worker. `server/`: optional Node HTTP transport.
- `public/wasm/`: checked-in C Wasm with verified fingerprint. Rebuild C changes with `npm.cmd run build:wasm` using official Emscripten 7.0.3 Docker or `EMCC`.

This is an educational database. Snapshot isolation allows write skew; it is not serializable. Costs estimate candidate/JOIN work, excluding preparation/projection/sort. B+ nodes stay in memory; pages store serialized MVCC images. WAL contains full redo images. Native commits sync files; browser durability completes at IndexedDB commit. One engine owns each directory/browser workspace.

Limits: 16 tables, 12 columns/table, 20,000 live rows/table, 60,000 versions/table, 191 UTF-8 bytes/TEXT,8191-byte SQL,2000 SQL result rows, one INNER equijoin and 16 active transactions. Browser files cap at 16 MB. Benchmarks report seven-sample medians and highest sample, not population p 95. Unavailable memory is shown as unavailable.

## Validation and backups

```powershell
npm.cmd test
npm.cmd run build:browser
npm.cmd run test:container
```

The independent C suite is documented in `c-only/README.md`. Tests use isolated databases.

Browser upgrades migrate format 1 records/history and retain the original state as `legacy-v 1-backup` in the same atomic transaction. Incompatible data stops migration without overwriting it; connection errors provide **Download original backup**. Old benchmarks are cleared to avoid mixing engine measurements. Clearing site data/private browsing can remove records. Export tables for copies. Records do not sync across visitors/devices. For native backups, stop the server and copy all of `data/`, including `dbx.pages` and `dbx.wal`; retain old JSON backups.
