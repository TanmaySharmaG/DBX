# DBX handoff — current scope

The user clarified: preserve the original React frontend, replace only C++ with C. Main deliverable: original dashboard with C17 engine and Advanced Lab for JOIN optimization, snapshot transactions/MVCC, WAL recovery, pages and buffers. Production: https://dbx-seven.vercel.app/.

Active C: `c-only/{core, storage, indexes, sql, inspect, demo}.c` and `engine/{json, bridge}.c`. Native and Wasm scripts compile C17. C++ is archived in `legacy/cpp-engine/`, never built. React/Node handle presentation/transport. The optional C GUI remains available.

Validation:27 Node tests plus 4 UI tests pass, covering C Wasm/native JOINs, conflicts, buffers, indexes, isolated demos, Unicode migration, oversized legacy rejection and restart. Browser build verifies the artifact fingerprint. Independent native core previously passed 791 assertions in release and sanitizer builds.

Browser IDB names are preserved. Schema 1 imports through C validation and backs up atomically as `legacy-v 1-backup`. Incompatible data stops migration without clearing storage. Schema 2 saves C pages/WAL/history/results atomically. Failed saves restore previous files and rollback transactions. Old benchmarks clear. Web Locks restrict one owner.

Web Students preserves Department TEXT; Departments sample joins DepartmentName. Standalone native seed uses DepartmentID. Advanced Lab transaction selection applies in SQL Editor. Request sequence `id` differs from `transactionId`.

Limits: 16 tables, 12 columns, 20 K rows/table, 60 K versions/table, 191 UTF-8 bytes/TEXT,8191-byte SQL,2000 results, one INNER equijoin, 16 transactions, 16 MB browser files. Snapshot isolation permits write skew. Optimizer costs exclude preparation/projection/sort. Pages hold serialized MVCC images; B+ nodes stay in memory; WAL holds full redo images. Wasm has 2 MB stack with overflow checks for nested demo/SQL calls.

See README.md for architecture/run/backup, VERCEL.md for browser hosting, RAILWAY.md for shared hosting and c-only/README.md for optional C CLI/GUI.

