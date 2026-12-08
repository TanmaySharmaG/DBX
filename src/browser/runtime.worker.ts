import type { BenchmarkJob, BenchmarkResult, HistoryEntry } from '../types';

type Wasm = { ccall: (name: string, result: string, types: string[], args: unknown[]) => string; FS: { mkdir: (path: string) => void; writeFile: (path: string, value: string) => void; readFile: (path: string, options: { encoding: string }) => string; analyzePath: (path: string) => { exists: boolean }; unlink: (path: string) => void } };
type Saved = { schema: 1; snapshot: string | null; history: HistoryEntry[]; results: BenchmarkResult[] };
const scope = self as unknown as { onmessage: (event: MessageEvent) => void; postMessage: (value: unknown) => void; location: Location };
let engine: Wasm;
let database: IDBDatabase;
let saved: Saved = { schema: 1, snapshot: null, history: [], results: [] };
let history: HistoryEntry[] = [], results: BenchmarkResult[] = [];
let growth: { timestamp: string; records: number }[] = [];
let job: BenchmarkJob = { status: 'idle', completed: 0, total: 0, current: null, error: null };
let benchmarkWorker: Worker | undefined;
let benchmarkRun = 0;
let queue = Promise.resolve();
const started = performance.now();
const isBenchmark = new URL(scope.location.href).searchParams.has('benchmark');
function call(input: object): any { return JSON.parse(engine.ccall('dbx_request', 'string', ['string'], [JSON.stringify(input)])); }
function initialize() { const result = JSON.parse(engine.ccall('dbx_init', 'string', [], [])); if (!result.ok) throw new Error(result.error); }
function snapshot(): string | null { return engine.FS.analyzePath('/data/dbx.json').exists ? engine.FS.readFile('/data/dbx.json', { encoding: 'utf8' }) : null; }
function restore(value: string | null) {
  if (value !== null) engine.FS.writeFile('/data/dbx.json', value);
  else if (engine.FS.analyzePath('/data/dbx.json').exists) engine.FS.unlink('/data/dbx.json');
  initialize();
}
async function loadWasm() {
  const moduleUrl = '/wasm/dbx-engine.mjs';
  const { default: createEngine } = await import(/* @vite-ignore */ moduleUrl);
  engine = await createEngine({ locateFile: (name: string) => `/wasm/${name}` });
  engine.FS.mkdir('/data');
}
function openDatabase(): Promise<IDBDatabase> {
  return new Promise((resolve, reject) => {
    const request = indexedDB.open('dbx-browser-v1', 1);
    request.onupgradeneeded = () => request.result.createObjectStore('workspace');
    request.onerror = () => reject(new Error('Browser storage is unavailable. Allow site storage and reload.'));
    request.onblocked = () => reject(new Error('Close other DBX tabs, then reload to open browser storage.'));
    request.onsuccess = () => { request.result.onversionchange = () => request.result.close(); resolve(request.result); };
  });
}
function readSaved(): Promise<Saved | undefined> {
  return new Promise((resolve, reject) => {
    const request = database.transaction('workspace').objectStore('workspace').get('current');
    request.onsuccess = () => resolve(request.result); request.onerror = () => reject(new Error('Cannot read the saved browser database.'));
  });
}
async function persist() {
  const next: Saved = { schema: 1, snapshot: snapshot(), history, results };
  try {
    if (new TextEncoder().encode(next.snapshot || '').length > 10 * 1024 * 1024) throw new Error('The browser demo is limited to a 10 MB database snapshot.');
    await new Promise<void>((resolve, reject) => {
      const transaction = database.transaction('workspace', 'readwrite');
      transaction.objectStore('workspace').put(next, 'current');
      transaction.oncomplete = () => resolve();
      transaction.onerror = transaction.onabort = () => reject(new Error('Browser storage could not save this change. Check available space and site storage permissions.'));
    });
    saved = structuredClone(next);
  } catch (error) {
    history = structuredClone(saved.history); results = structuredClone(saved.results); restore(saved.snapshot);
    throw new Error(`${(error as Error).message} Your previous saved data has been kept.`);
  }
}
function trackGrowth() { growth.push({ timestamp: new Date().toISOString(), records: call({ action: 'stats' }).records }); growth = growth.slice(-100); }
async function boot() {
  await loadWasm(); database = await openDatabase();
  const existing = await readSaved();
  if (existing) {
    if (existing.schema !== 1 || !Array.isArray(existing.history) || !Array.isArray(existing.results) || (existing.snapshot !== null && typeof existing.snapshot !== 'string')) throw new Error('Saved browser data is invalid. Export any recoverable data before clearing site storage.');
    saved = existing; history = structuredClone(saved.history); results = structuredClone(saved.results);
  }
  restore(saved.snapshot);
  if (!existing) { const seed = call({ action: 'seed' }); if (!seed.ok) throw new Error(seed.error); await persist(); }
  trackGrowth();
}
let ready: Promise<void>;
if (isBenchmark) ready = loadWasm().then(initialize);
else ready = new Promise<void>((resolve, reject) => {
  if (!navigator.locks) { reject(new Error('This browser needs Web Locks support. Open DBX in a current Chrome, Edge, Safari, or Firefox browser.')); return; }
  void navigator.locks.request('dbx-browser-workspace', { ifAvailable: true }, async lock => {
    if (!lock) throw new Error('DBX is already open in another tab. Close that tab, then reload here to use the same saved database.');
    try { await boot(); resolve(); } catch (error) { reject(error); }
    // One tab owns the database until its worker is closed; avoids lost writes.
    await new Promise(() => {});
  }).catch(reject);
});
// A startup failure is reported to every waiting API caller.
void ready.catch(() => {});

function enqueue<T>(fn: () => Promise<T>): Promise<T> {
  const task = queue.then(fn); queue = task.then(() => {}, () => {}); return task;
}
function stopBenchmark() { ++benchmarkRun; benchmarkWorker?.terminate(); benchmarkWorker = undefined; }
function startBenchmarks(sizes: number[]) {
  stopBenchmark(); const run = benchmarkRun;
  job = { status: 'running', completed: 0, total: sizes.length, current: sizes[0], error: null };
  const url = new URL(scope.location.href); url.searchParams.set('benchmark', '1');
  const worker = new Worker(url, { type: 'module' });
  benchmarkWorker = worker;
  worker.onerror = () => { if (run === benchmarkRun) { job.status = 'error'; job.error = 'Benchmark worker stopped. Try a smaller dataset.'; job.current = null; stopBenchmark(); } };
  worker.onmessage = ({ data }) => {
    void enqueue(async () => {
      if (run !== benchmarkRun) return;
      try {
        if (data.error || !data.value?.ok) throw new Error(data.error || data.value?.error || 'Benchmark failed.');
        const row = { ...data.value, timestamp: new Date().toISOString(), platform: 'Browser WebAssembly', cpu: 'Your device · C++ compiled with Emscripten' };
        results = [...results.filter(r => r.records !== row.records), row].sort((a, b) => a.records - b.records);
        await persist(); ++job.completed;
        if (job.completed === sizes.length) { job.status = 'complete'; job.current = null; stopBenchmark(); }
        else { job.current = sizes[job.completed]; worker.postMessage({ id: job.completed, path: 'benchmark', input: { records: job.current } }); }
      } catch (error) { job.status = 'error'; job.error = (error as Error).message; job.current = null; stopBenchmark(); }
    });
  };
  worker.postMessage({ id: 0, path: 'benchmark', input: { records: sizes[0] } });
}
async function handle(path: string, input: any = {}) {
  await ready;
  if (isBenchmark) return call({ action: 'benchmark', records: input.records });
  if (path === 'overview') return { ...call({ action: 'stats' }), engine: 'DBX C++17 · WebAssembly', storageMode: 'Browser IndexedDB; indexes in memory', deployment: { mode: 'browser', publicUrl: scope.location.origin, passwordProtected: false, storagePath: 'This browser · IndexedDB' }, historyCount: history.length, historyAverageMs: history.length ? history.reduce((s,h) => s + h.executionMs, 0) / history.length : 0, historySuccess: history.filter(h => h.ok).length, history: history.slice(0,60), growth, uptimeSeconds: (performance.now() - started) / 1000 };
  if (path === 'tables') return call({ action: 'tables' });
  if (path === 'history') return { history };
  if (path === 'benchmarks') return { results, job };
  if (path === 'benchmarks/cancel') { if (job.status === 'running') { stopBenchmark(); job.status = 'cancelled'; job.current = null; } return { job }; }
  if (path === 'benchmarks/run') {
    if (job.status === 'running') throw new Error('A benchmark is already running.');
    if (!Array.isArray(input.sizes) || !input.sizes.length || input.sizes.length > 3 || input.sizes.some((n: number) => ![1000,10000,50000].includes(n))) throw new Error('Choose browser benchmark sizes from 1K, 10K, and 50K.');
    startBenchmarks([...new Set<number>(input.sizes)]); return { job };
  }
  if (path === 'seed') { const result = call({ action: 'seed' }); if (result.ok) { await persist(); trackGrowth(); } return result; }
  if (path === 'query') {
    if (typeof input.sql !== 'string' || !input.sql.trim() || input.sql.length > 65536) throw new Error('Enter one SQL statement, up to 64 KiB.');
    const strategy = input.strategy || 'auto'; if (!['auto','linear','skip'].includes(strategy)) throw new Error('Unknown execution strategy.');
    const start = performance.now(); const result = call({ action: 'query', sql: input.sql, strategy }); result.roundTripMs = performance.now() - start;
    history = [{ id: crypto.randomUUID(), sql: input.sql, strategy, timestamp: new Date().toISOString(), ok: result.ok, type: result.type, executionMs: result.executionMs, roundTripMs: result.roundTripMs, accessPath: result.accessPath, cacheStatus: result.cacheStatus, rows: result.rowCount ?? result.affectedRows ?? 0, error: result.error || null }, ...history].slice(0,10000);
    await persist(); if (result.ok && result.type !== 'SELECT') trackGrowth(); return result;
  }
  if (path === 'browse' || path === 'inspect') return call({ ...input, action: path });
  throw new Error('Unknown browser engine request.');
}
scope.onmessage = ({ data }) => {
  void enqueue(() => handle(data.path, data.input)).then(value => scope.postMessage({ id: data.id, value }), error => scope.postMessage({ id: data.id, error: error instanceof Error ? error.message : 'Browser engine failed.' }));
};
