import { browserApi } from './browser/client';
export const browserMode = typeof __DBX_BROWSER__ !== 'undefined' && __DBX_BROWSER__;
export async function api<T>(path: string, input?: unknown, signal?: AbortSignal): Promise<T> {
  if (browserMode) return browserApi<T>(path, input, signal);
  const response = await fetch(`/api/${path}`, { method: input === undefined ? 'GET' : 'POST', headers: input === undefined ? undefined : { 'Content-Type': 'application/json' }, body: input === undefined ? undefined : JSON.stringify(input), signal });
  if (!response.headers.get('content-type')?.includes('application/json')) throw new Error('The DBX API did not respond with JSON. Check that the local backend is running.');
  const data = await response.json();
  if (!response.ok) throw new Error(data.error || `Request failed (${response.status}).`);
  return data as T;
}
export const number = (n: number) => new Intl.NumberFormat('en-IN').format(n);
export const ms = (n: number) => n < 0.001 ? '<0.001' : n.toFixed(n < 1 ? 3 : 2);
export const bytes = (n: number | null) => n === null ? 'Unavailable' : n < 1024 ? `${n} B` : n < 1024 ** 2 ? `${(n / 1024).toFixed(1)} KB` : `${(n / 1024 ** 2).toFixed(1)} MB`;
export const time = (s: string) => new Date(s).toLocaleTimeString([], { hour: '2-digit', minute: '2-digit', second: '2-digit' });
export const literal = (value: string | number | null) => value === null ? 'NULL' : typeof value === 'number' ? String(value) : `'${value.replaceAll("'", "''")}'`;
export function download(name: string, content: string, type = 'text/plain') { const url = URL.createObjectURL(new Blob([content], { type })); const a = document.createElement('a'); a.href = url; a.download = name; a.click(); setTimeout(() => URL.revokeObjectURL(url), 1000); }
