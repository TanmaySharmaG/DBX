# C engine with original web frontend — validation

- Source delivery: original React dashboard retained; active engine/JSON adapter compile as C17. Historical C++ is archived and excluded from builds.
- Automated suite: 27 Node tests and 4 UI tests passed. Native and actual WebAssembly exercise SQL/index behavior, JOIN equivalence, snapshot conflicts, page-buffer hits, isolated recovery/MVCC/page/JOIN demos, legacy Unicode import, rejection without partial publication, and restart persistence.
- Production browser build: passed with C source fingerprint verification. Existing large-client-chunk warning remains non-fatal.
- Linux container: GCC C17 build, protected HTML/assets/API, actual C query, dynamic port, non-root runtime, persistent-volume restart and invalid-hosting-configuration checks passed.
- Vercel production: deployment for fbefe5d marked Ready/Current; https://dbx-seven.vercel.app/ shows C17 WebAssembly and the original interface.
- Live browser checks: original history migrated, Departments sample added without replacing Students; both JOIN plans returned 11 identical rows; data/history survived reload; 1K/10K/20K C benchmarks completed in the separate worker. Local UI additionally verified transaction begin/rollback, checkpoint/page-buffer controls, actual B+ diagram and isolated WAL recovery report.
- Screenshots saved locally in reports/screenshots/c-web-dashboard.jpg and c-web-advanced-lab.jpg (not committed).

Limits and durability boundaries are documented in README.md. Data remains per browser/device in Vercel mode. No existing local database was uploaded.
