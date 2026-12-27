# DBX 2.0 — Database Engine and Native Workbench in C

This is the **C-only project for submission**. Every application implementation file, the Windows interface, the CLI, the test suite and the build driver is C17 (`.c` / `.h`). It does not use C++, React, JavaScript, Python, Node, SQLite, or an embedded browser. Windows system libraries supply the native controls and drawing APIs. The portable engine/CLI use the C standard library and small OS-specific file-lock/sync routines.

The earlier Vercel website is a separate historical version in the parent repository. It is not the C-only deliverable. Its local data and engine files have not been overwritten or silently converted.

## Start on this Windows computer

Double-click **`build/dbx-gui.exe`**. The compiled executable is already provided locally. Click **Load sample data**, then **Run SQL**. A 24-row Students table and four-row Departments table support the initial JOIN example.

The native app provides:

- SQL editing, results, CSV export, automatic/forced execution strategies and an execution-plan diagram drawn with C/Win32 GDI.
- Hash and nested-loop INNER JOIN, predicate pushdown, heuristic cost comparison and `EXPLAIN ANALYZE` with estimates and actual counters.
- Multiple selectable snapshot transactions, read-your-writes, commit, rollback, write-conflict detection and version inspection.
- Fixed 4 KB checkpoint pages with CRC32, an eight-frame LRU page buffer, durable redo WAL records, commit markers, recovery and checkpoint/vacuum controls.
- Real C B+ tree, chained hash index, character trie, skip list, Bloom filter, bounded LRU result cache and top-K min heap.
- Four isolated demonstrations: JOIN comparison, MVCC conflicts, WAL replay and page buffering. These demos use temporary databases and do not alter the working database.
- Reproducible native benchmarks. Times are actual measurements on the current computer.

Your C database lives in **`data/` inside this folder**. The GUI locates it relative to its executable. The command-line version uses `data/` relative to the current working directory unless `--data` is supplied. Only one engine process may open a particular data directory at a time; close the GUI before opening the same database in the CLI.

This is now a native application, so it does not deploy to Vercel and cannot be opened as a phone website. You can share the standalone project ZIP or Windows executable with your teacher/friend. A ZIP is supplied in the parent `reports/` folder when packaged.

## Build using C only

Run commands from this `c-only` directory. On this computer the portable C compiler is already installed in the parent's `.tools/` folder:

```powershell
& '..\.tools\llvm-mingw-20261202-ucrt-x86_64\bin\clang.exe' -std=c17 -O2 build.c -o build-c.exe
.\build-c.exe
.\build-c.exe test
```

The builder discovers that local compiler. On a different Windows computer, set `CC` to the full path of a MinGW-compatible C17 compiler (Clang or GCC), compile `build.c` using that compiler, and run the resulting builder. MSVC is not the tested build path. Windows GUI builds use `-mwindows -municode -luser32 -lgdi32`.

For Linux/macOS, the portable CLI and engine can be built with a system C17 compiler; the Win32 interface is Windows-specific:

```sh
cc -std=c17 -O2 build.c -o build-c
./build-c
./build-c test
./build/dbx --help
```

Windows builds are validated with `-std=c17 -Wall -Wextra -Wpedantic -Werror`. The bootstrap builder itself is C. No package manager or third-party runtime is required by the application.

## Demonstration for your teacher

1. **Explain a JOIN.** Load samples and run the pre-filled query. Click Explain/analyze, then Plan diagram. Show the estimated and actual filter cardinalities and JOIN counters.
2. **Compare algorithms.** Click Compare plans. Both algorithms must return the same row multiset. Hash JOIN probes a hash table; nested-loop JOIN compares row pairs. Compare work counts as well as times. Tiny datasets may favor nested loops; measured latency also includes preparation and allocation costs.
3. **Demonstrate isolation.** Start T1, query ID 103, then start T2 and update that student's marks. Commit T2. Switch back to T1: it still sees the old marks. An autocommit/new read sees the new marks. A conflicting T1 write is rejected at commit; rollback remains available.
4. **Inspect versions and pages.** Open MVCC versions; birth/death revision intervals are real. Checkpoint and open Pages/buffer. Page IDs, occupancy, CRC32 and buffer counters come from actual storage reads. Vacuum retains versions still needed by active snapshots.
5. **Demonstrate recovery.** WAL recovery demo commits without a new checkpoint and reopens using the WAL. The C tests go further: child processes terminate at two actual durability boundaries. Before the commit marker the write disappears; after the durable marker it is replayed.
6. **Discuss limitations honestly.** Snapshot isolation permits write skew. WAL records contain complete post-commit images, not fine-grained row deltas. Pages hold a serialized MVCC image stream; B+ nodes are not yet disk-resident. The optimizer uses a bounded heuristic model, not a production cardinality estimator.

## SQL examples

```sql
SELECT s.Name, d.DepartmentName, s.Marks
FROM Students AS s
JOIN Departments AS d ON s.DepartmentID = d.ID
WHERE s.Marks >= 80
ORDER BY s.ID;

EXPLAIN ANALYZE SELECT COUNT(*)
FROM Students s JOIN Departments d ON s.DepartmentID = d.ID;

BEGIN;
UPDATE Students SET Marks = 99 WHERE ID = 103;
SELECT Name, Marks FROM Students WHERE ID = 103;
ROLLBACK;
```

Execute one statement per click. `EXPLAIN ANALYZE` actually executes the SELECT and measures work; plain `EXPLAIN` is rejected instead of being misrepresented as non-executing analysis. Schema creation uses autocommit and is not part of a user transaction.

The native CLI supports `.help`, `.tables`, `.stats`, `.indexes Students Marks`, `.versions`, `.pages`, `.checkpoint`, `.vacuum`, `.begin`, `.use ID`, `.commit`, `.rollback`, `.strategy hash`, `.compare SELECT ...`, `.demo mvcc`, `.benchmark 10000` and `.export result.csv`.

For a single noninteractive command:

```powershell
.\build\dbx.exe --data data --execute '.demo mvcc'
```

## Implementation and boundaries

| File | Responsibility |
| --- | --- |
| `dbx.h` | Typed C data model and engine API |
| `core.c` | Version visibility, write sets, validation, commit, rollback and vacuum |
| `sql.c` | Lexer/parser, filtering, projection, sorting, JOIN algorithms, plans and cache |
| `indexes.c` | B+ tree splitting/leaf links, hash chains, Bloom, trie, skip list and heap |
| `storage.c` | Portable binary encoding, page checksums, LRU buffer, WAL, sync and replay |
| `inspect.c` | Reports, observed column statistics, benchmarks, seed data and exports |
| `demo.c` | Isolated experiments and result-multiset comparison |
| `gui.c` | Native Win32 interface and graphical plan, entirely in C |
| `main.c` | Portable command-line interface |
| `tests.c` | Correctness, recovery, conflict, cache, type and parser tests in C |
| `build.c` | Native C build/test driver |

Limits: 16 tables, 12 columns/table, 191-byte TEXT values, 20,000 live rows/table, 60,000 retained versions/table, 16 active transactions, 2,000 returned rows, 1,000,000 intermediate JOIN pairs and a 64 MB serialized image. The GUI previews up to 100 result rows; CSV contains all returned rows. Use explicit ordering with LIMIT/OFFSET when comparing plans. Names are case-insensitive; text values and trie prefixes are case-sensitive.

There is no OR, GROUP BY, multi-join chain, LEFT JOIN, foreign key enforcement, ALTER, DROP, serializable isolation or general SQL compatibility. SQL timings include allocation and index preparation; cost units explicitly exclude snapshot materialization, per-query filter-index preparation, projection and sorting. Statistics screens show observed distinct counts and histograms, while query selectivity uses a documented lightweight heuristic.

WAL uses flush + OS file sync. Recovery validates committed images and ignores/truncates an incomplete final uncommitted record. Invalid committed records or checkpoint checksums cause startup to fail without silently replacing the database. A failed WAL durability operation marks the engine unusable until reopened because the outcome could be uncertain. Checkpoints are written to a temporary file, synced, atomically installed and only then followed by WAL reset. Back up the data directory with the engine closed. This is an educational engine, not a production database.
