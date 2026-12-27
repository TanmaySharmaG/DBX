let worker: Worker | undefined;
let sequence = 0;
const pending = new Map<number, { resolve: (value: any) => void; reject: (error: Error) => void }>();
export function browserApi<T>(path: string, input?: unknown, signal?: AbortSignal): Promise<T> {
  if (signal?.aborted) return Promise.reject(new DOMException('Request cancelled.', 'AbortError'));
  if (!worker) {
    worker = new Worker(new URL('./c-runtime.worker.ts', import.meta.url), { type: 'module' });
    worker.onmessage = ({ data }) => {
      const request = pending.get(data.id); if (!request) return;
      pending.delete(data.id);
      if (data.error) request.reject(new Error(data.error)); else request.resolve(data.value);
    };
    worker.onerror = () => {
      for (const request of pending.values()) request.reject(new Error('The browser engine stopped. Reload this page to reconnect to your saved database.'));
      pending.clear(); worker?.terminate(); worker = undefined;
    };
  }
  const id = ++sequence;
  return new Promise<T>((resolve, reject) => {
    const abort = () => { pending.delete(id); reject(new DOMException('Request cancelled.', 'AbortError')); };
    pending.set(id, { resolve: value => { signal?.removeEventListener('abort', abort); resolve(value); }, reject: error => { signal?.removeEventListener('abort', abort); reject(error); } });
    signal?.addEventListener('abort', abort, { once: true });
    worker!.postMessage({ id, path, input });
  });
}
