import type { BenchmarkJob, BenchmarkResult, HistoryEntry } from '../types';
type Files = { pages: Uint8Array | null; wal: Uint8Array | null };
type Saved = { schema: 2; files: Files; history: HistoryEntry[]; results: BenchmarkResult[] };
type Legacy = { schema: 1; snapshot: string | null; history: HistoryEntry[]; results: BenchmarkResult[] };
type Wasm = { ccall: (name: string, result: string, types: string[], args: unknown[]) => string; FS: { mkdir: (path: string) => void; writeFile: (path: string, value: Uint8Array) => void; readFile: (path: string) => Uint8Array; analyzePath: (path: string) => { exists: boolean }; unlink: (path: string) => void } };
const scope = self as unknown as { onmessage: (event: MessageEvent) => void; postMessage: (value: unknown) => void; location: Location };
let engine: Wasm, database: IDBDatabase;
let saved: Saved = { schema: 2, files: { pages: null, wal: null }, history: [], results: [] };
let history: HistoryEntry[] = [], results: BenchmarkResult[] = [];
let legacyBackup: Legacy | null = null, needsMigrationBackup = false;
let growth: { timestamp: string; records: number }[] = [];
let job: BenchmarkJob = { status: 'idle', completed: 0, total: 0, current: null, error: null };
let benchmarkWorker: Worker | undefined, benchmarkRun = 0;
let queue = Promise.resolve();
const started = performance.now();
const isBenchmark = new URL(scope.location.href).searchParams.has('benchmark');
function call(input: object): any { return JSON.parse(engine.ccall('dbx_request', 'string', ['string'], [JSON.stringify(input)])); }
function initialize() { const result = JSON.parse(engine.ccall('dbx_init', 'string', [], [])); if (!result.ok) throw new Error(result.error); }
function files(): Files {
  const read = (name: string) => engine.FS.analyzePath(`/data/${name}`).exists ? engine.FS.readFile(`/data/${name}`).slice() : null;
  return { pages: read('dbx.pages'), wal: read('dbx.wal') };
}
function restore(value: Files) {
  for (const name of ['dbx.pages', 'dbx.wal', 'dbx.pages.tmp']) if (engine.FS.analyzePath(`/data/${name}`).exists) engine.FS.unlink(`/data/${name}`);
  if (value.pages) engine.FS.writeFile('/data/dbx.pages', value.pages);
  if (value.wal) engine.FS.writeFile('/data/dbx.wal', value.wal);
  initialize();
}
async function loadWasm() {
  const moduleUrl = '/wasm/dbx-engine.mjs';
  const { default: createEngine } = await import(/* @vite-ignore */ moduleUrl);
  engine = await createEngine({ locateFile: (name: string) => `/wasm/${name}` }); engine.FS.mkdir('/data');
}
function openDatabase(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open('dbx-browser-v1', 1);
    request.onupgradeneeded = () => request.result.createObjectStore('workspace');
    request.onerror = () => reject(new Error('Browser storage is unavailable. Allow site storage and reload.'));
    request.onblocked = () => reject(new Error('Close other DBX tabs, then reload.'));
    request.onsuccess = () => { request.result.onversionchange = () => request.result.close(); resolve(request.result); };
  });
}
async function readSaved(key = 'current'): Promise<any> {
  return new Promise((resolve, reject) => { const request = database.transaction('workspace').objectStore('workspace').get(key); request.onsuccess = () => resolve(request.result); request.onerror = () => reject(new Error('Cannot read the saved browser database.')); });
}
async function persist() {
  try {
    let nextFiles = files();
    // Compact full-image redo records before storing the next atomic state.
    if ((nextFiles.wal?.byteLength || 0) > 2 * 1024 * 1024) { const checkpoint = call({ action: 'storage_action', operation: 'checkpoint' }); if (!checkpoint.ok) throw new Error(checkpoint.error); nextFiles = files(); }
    const next: Saved = { schema: 2, files: nextFiles, history, results };
    if ((nextFiles.pages?.byteLength || 0) + (nextFiles.wal?.byteLength || 0) > 16 * 1024 * 1024) throw new Error('This browser demo is limited to 16 MB of C database files.');
    await new Promise<void>((resolve, reject) => {
      const transaction = database.transaction('workspace', 'readwrite'), store = transaction.objectStore('workspace');
      if (needsMigrationBackup && legacyBackup) store.put(legacyBackup, 'legacy-v1-backup');
      store.put(next, 'current');
      transaction.oncomplete = () => resolve();
      transaction.onerror = transaction.onabort = () => reject(new Error('Browser storage could not save the change. Check available space and site storage permissions.'));
    });
    saved = structuredClone(next); needsMigrationBackup = false;
  } catch (error) {
    history = structuredClone(saved.history); results = structuredClone(saved.results); restore(saved.files);
    throw new Error(`${(error as Error).message} Previous saved records were restored; open transactions were rolled back.`);
  }
}
function trackGrowth() { growth.push({ timestamp: new Date().toISOString(), records: call({ action: 'stats' }).records }); growth = growth.slice(-100); }
async function boot() {
  await loadWasm(); database = await openDatabase(); const existing = await readSaved();
  if (existing?.schema === 2) {
    if (!existing.files || !Array.isArray(existing.history) || !Array.isArray(existing.results) || (existing.files.pages !== null && !(existing.files.pages instanceof Uint8Array)) || (existing.files.wal !== null && !(existing.files.wal instanceof Uint8Array))) throw new Error('Saved C database is invalid. Do not clear site storage; export a backup first.');
    saved = existing; history = structuredClone(saved.history); results = structuredClone(saved.results); restore(saved.files);
  } else if (existing?.schema === 1) {
    legacyBackup = existing; needsMigrationBackup = true;
    if (!Array.isArray(existing.history) || !Array.isArray(existing.results) || (existing.snapshot !== null && typeof existing.snapshot !== 'string')) throw new Error('Existing browser data is invalid. It has not been changed.');
    initialize();
    if (existing.snapshot) { const imported = call({ action: 'import', snapshot: JSON.parse(existing.snapshot) }); if (!imported.ok) throw new Error(`C migration stopped: ${imported.error} Use Download original backup before changing site storage.`); }
    history = structuredClone(existing.history); results = []; await persist();
  } else if (!existing) {
    initialize(); const seed = call({ action: 'seed' }); if (!seed.ok) throw new Error(seed.error); await persist();
  } else throw new Error('Unknown saved-data version. Existing data has not been changed.');
  trackGrowth();
}
let ready: Promise<void>;
if (isBenchmark) ready = loadWasm().then(initialize);
else ready = new Promise<void>((resolve, reject) => {
  if (!navigator.locks) { reject(new Error('Open DBX in a current browser with Web Locks support.')); return; }
  void navigator.locks.request('dbx-browser-workspace', { ifAvailable: true }, async lock => {
    if (!lock) throw new Error('DBX is already open in another tab. Close it, then reload here to use the saved database.');
    try { await boot(); resolve(); } catch (error) { reject(error); }
    await new Promise(() => {});
  }).catch(reject);
});
void ready.catch(() => {});
function enqueue<T>(fn: () => Promise<T>): Promise<T> { const task = queue.then(fn); queue = task.then(() => {}, () => {}); return task; }
function stopBenchmark() { ++benchmarkRun; benchmarkWorker?.terminate(); benchmarkWorker = undefined; }
function startBenchmarks(sizes: number[]) {
  stopBenchmark(); const run = benchmarkRun;
  job = { status: 'running', completed: 0, total: sizes.length, current: sizes[0], error: null };
  const url = new URL(scope.location.href); url.searchParams.set('benchmark', '1');
  const worker = new Worker(url, { type: 'module' }); benchmarkWorker = worker;
  worker.onerror = () => { if (run === benchmarkRun) { job.status = 'error'; job.error = 'Benchmark worker stopped. Try a smaller dataset.'; job.current = null; stopBenchmark(); } };
  worker.onmessage = ({ data }) => {
    void enqueue(async () => {
      if (run !== benchmarkRun) return;
      try {
        if (data.error || !data.value?.ok) throw new Error(data.error || data.value?.error || 'Benchmark failed.');
        const row = { ...data.value, timestamp: new Date().toISOString(), platform: 'Browser WebAssembly', cpu: 'Your device · C17 compiled with Emscripten' };
        results = [...results.filter(r => r.records !== row.records), row].sort((a, b) => a.records - b.records); await persist(); ++job.completed;
        if (job.completed === sizes.length) { job.status = 'complete'; job.current = null; stopBenchmark(); }
        else { job.current = sizes[job.completed]; worker.postMessage({ id: job.completed, path: 'benchmark', input: { records: job.current } }); }
      } catch (error) { job.status = 'error'; job.error = (error as Error).message; job.current = null; stopBenchmark(); }
    });
  };
  worker.postMessage({ id: 0, path: 'benchmark', input: { records: sizes[0] } });
}
async function handle(path: string, input: any = {}) {
  if (path === 'backup') { if (!database) throw new Error('Database has not opened yet. Try again after the connection message appears.'); return { backup: legacyBackup || await readSaved('legacy-v1-backup') || await readSaved() }; }
  await ready;
  if (isBenchmark) return call({ action: 'benchmark', records: input.records });
  if (path === 'overview') return { ...call({ action: 'stats' }), deployment: { mode: 'browser', publicUrl: scope.location.origin, passwordProtected: false, storagePath: 'This browser · C pages + WAL in IndexedDB' }, historyCount: history.length, historyAverageMs: history.length ? history.reduce((s,h) => s + h.executionMs, 0) / history.length : 0, historySuccess: history.filter(h => h.ok).length, history: history.slice(0,60), growth, uptimeSeconds: (performance.now() - started) / 1000 };
  if (path === 'tables') return call({ action: 'tables' });
  if (path === 'history') return { history };
  if (path === 'benchmarks') return { results, job };
  if (path === 'benchmarks/cancel') { if (job.status === 'running') { stopBenchmark(); job.status = 'cancelled'; job.current = null; } return { job }; }
  if (path === 'benchmarks/run') {
    if (job.status === 'running') throw new Error('A benchmark is already running.');
    if (!Array.isArray(input.sizes) || !input.sizes.length || input.sizes.length > 3 || input.sizes.some((n: number) => ![1000,10000,20000].includes(n))) throw new Error('Choose C benchmark sizes from 1K, 10K, and 20K.');
    startBenchmarks([...new Set<number>(input.sizes)]); return { job };
  }
  if (path === 'query') {
    if (typeof input.sql !== 'string' || !input.sql.trim() || new TextEncoder().encode(input.sql).length > 8191) throw new Error('Enter one SQL statement, up to 8191 bytes.');
    const start = performance.now(), result = call({ ...input, action: 'query' }); result.roundTripMs = performance.now() - start;
    history = [{ id: crypto.randomUUID(), sql: input.sql, strategy: input.strategy || 'auto', timestamp: new Date().toISOString(), ok: result.ok, type: result.type, executionMs: result.executionMs, roundTripMs: result.roundTripMs, accessPath: result.accessPath, cacheStatus: result.cacheStatus, rows: result.rowCount ?? result.affectedRows ?? 0, error: result.error || null }, ...history].slice(0,10000);
    await persist(); if (result.ok && result.type !== 'SELECT') trackGrowth(); return result;
  }
  const actions: Record<string,string> = { browse:'browse', inspect:'inspect', seed:'seed', 'lab/transactions':'transactions', 'lab/transaction':'transaction', 'lab/storage':'storage', 'lab/storage-action':'storage_action', 'lab/departments':'seed_departments', 'lab/demo':'demo' };
  if (actions[path]) { const result = call({ ...input, action: actions[path] }); if (result.ok !== false && ['seed','lab/transaction','lab/storage-action','lab/departments'].includes(path)) { await persist(); trackGrowth(); } return result; }
  throw new Error('Unknown C engine request.');
}
scope.onmessage = ({ data }) => { void enqueue(() => handle(data.path,data.input)).then(value => scope.postMessage({ id:data.id,value }),error => scope.postMessage({ id:data.id,error:error instanceof Error?error.message:'C engine failed.' })); };
