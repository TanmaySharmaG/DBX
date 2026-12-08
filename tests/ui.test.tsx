import React from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { act, cleanup, fireEvent, render, screen, waitFor } from '@testing-library/react';
import Tables from '../src/Tables';
import Structures from '../src/Structures';
import { Modal } from '../src/ui';
import { api } from '../src/api';
import type { Table } from '../src/types';
vi.mock('../src/api', async () => ({ ...await vi.importActual('../src/api'), api: vi.fn() }));
const students: Table = { name: 'Students', columns: [{ name: 'ID', type: 'INT', primary: true }, { name: 'Name', type: 'TEXT' }, { name: 'Marks', type: 'REAL' }], primaryKey: 'ID', recordCount: 1, indexCount: 7 };
const courses: Table = { name: 'Courses', columns: [{ name: 'Code', type: 'TEXT', primary: true }], primaryKey: 'Code', recordCount: 0, indexCount: 3 };
const props = { refresh: async () => {}, notify: () => {}, openEditor: () => {}, loadSample: async () => {}, seedBusy: false };
afterEach(() => { cleanup(); vi.clearAllMocks(); });
describe('observed browser regressions', () => {
  it('never renders records from one table with another table schema', async () => {
    vi.mocked(api).mockImplementation(async (_path, input: any) => input.table === 'Students' ? { ok: true, table: 'Students', columns: students.columns, rows: [[103, 'Anika', 76]], total: 1, page: 1, pageSize: 25, primaryKey: 'ID' } as any : new Promise(() => {}));
    const view = render(<Tables {...props} tables={[students, courses]} selectedTable="Students" setSelectedTable={() => {}} />);
    await screen.findByText('Anika');
    view.rerender(<Tables {...props} tables={[students, courses]} selectedTable="Courses" setSelectedTable={() => {}} />);
    expect(screen.queryByText('Anika')).toBeNull();
    expect(screen.getByRole('heading', { name: 'Courses' })).toBeTruthy();
  });
  it('never passes a B+ tree snapshot to the hash view while its request is pending', async () => {
    vi.mocked(api).mockImplementation(async (_path, input: any) => input.structure === 'bplus' ? { leaf: true, keys: [76], counts: [1], children: [], table: 'Students', column: 'Marks', recordCount: 1 } as any : new Promise(() => {}));
    render(<Structures {...props} tables={[students]} refreshKey={1} />);
    await screen.findByRole('img', { name: 'Live B+ tree with linked leaves' });
    fireEvent.click(screen.getByRole('button', { name: 'Hash Table', exact: true }));
    expect(screen.getByRole('heading', { name: 'Hash Table', exact: true })).toBeTruthy();
    expect(screen.queryByRole('img', { name: 'Live B+ tree with linked leaves' })).toBeNull();
  });
  it('preserves input focus when a parent rerenders a modal with a new close callback', () => {
    function Form() { const [value, setValue] = React.useState(''); return <Modal title="Test form" onClose={() => {}}><input aria-label="Typed value" value={value} onChange={e => setValue(e.target.value)} /></Modal>; }
    render(<Form />); const input = screen.getByLabelText('Typed value'); input.focus(); fireEvent.change(input, { target: { value: 'a' } }); expect(document.activeElement).toBe(input); fireEvent.change(input, { target: { value: 'ab' } }); expect(document.activeElement).toBe(input);
  });
  it('ignores a completed lookup result after its structure was changed', async () => {
    let complete!: (value: any) => void;
    vi.mocked(api).mockImplementation(async (path, input: any) => path === 'query' ? new Promise(resolve => { complete = resolve; }) : input.structure === 'hash' ? new Promise(() => {}) : { leaf: true, keys: [76], children: [], table: 'Students', recordCount: 1 } as any);
    render(<Structures {...props} tables={[students]} refreshKey={1} />);
    await screen.findByRole('img', { name: 'Live B+ tree with linked leaves' });
    fireEvent.click(screen.getByRole('button', { name: 'Run lookup', exact: true }));
    fireEvent.click(screen.getByRole('button', { name: 'Hash Table', exact: true }));
    // Keep the hash snapshot pending; only resolve the previous range lookup.
    await act(async () => { complete({ ok: true, rowCount: 777, accessPath: 'B+ Tree range index', executionMs: 1, cacheStatus: 'MISS', type: 'SELECT' }); });
    expect(screen.queryByText('777 rows matched')).toBeNull();
  });
});
