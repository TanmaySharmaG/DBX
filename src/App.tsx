import { useCallback, useEffect, useRef, useState } from 'react';
import { Activity, ArrowDownToLine, Box, ChevronDown, ChevronRight, CircleHelp, Command, Database, ExternalLink, Folder, HardDrive, History, LayoutDashboard, Menu, Moon, PanelLeftClose, PanelLeftOpen, Search, Settings2, Sun, Table2, Terminal, X } from 'lucide-react';
import { api, browserMode, download } from './api';
import type { OverviewData, Page, Table } from './types';
import { Badge, Button, ErrorBox, Modal, Toast } from './ui';
import Overview from './Overview';
import Editor from './Editor';
import Tables from './Tables';
import Structures from './Structures';
import AdvancedLab from './AdvancedLab';
import { HistoryPage, PerformancePage, SettingsPage, StoragePage } from './pages';

export const navigation: { name: Page; icon: typeof Database; group: string }[] = [
  { name: 'Overview', icon: LayoutDashboard, group: 'WORKSPACE' }, { name: 'SQL Editor', icon: Terminal, group: '' }, { name: 'Tables', icon: Table2, group: '' }, { name: 'Data Structures', icon: Box, group: '' }, { name: 'Advanced Lab', icon: Box, group: 'ENGINE LAB' }, { name: 'Query History', icon: History, group: 'OBSERVABILITY' }, { name: 'Performance', icon: Activity, group: '' }, { name: 'Storage', icon: HardDrive, group: '' }, { name: 'Settings', icon: Settings2, group: 'PROJECT' },
];
const initialSql = '-- Find a student using the primary-key index\nSELECT * FROM Students WHERE ID = 103;';
function getPage(): Page { const hash = decodeURIComponent(location.hash.slice(1)); return navigation.find(n => n.name === hash)?.name || 'Overview'; }
export default function App() {
  const [page, setPage] = useState<Page>(getPage);
  const [data, setData] = useState<OverviewData | null>(null);
  const [tables, setTables] = useState<Table[]>([]);
  const [error, setError] = useState('');
  const [online, setOnline] = useState(false);
  const [collapsed, setCollapsed] = useState(false);
  const [mobileOpen, setMobileOpen] = useState(false);
  const [searchOpen, setSearchOpen] = useState(false);
  const [helpOpen, setHelpOpen] = useState(false);
  const [search, setSearch] = useState('');
  const [theme, setTheme] = useState(() => localStorage.getItem('dbx.theme') || 'dark');
  const [reduced, setReduced] = useState(() => localStorage.getItem('dbx.reducedMotion') === 'true');
  const [projectName, setProjectName] = useState(() => localStorage.getItem('dbx.projectName') || 'dbx-workspace');
  const [sql, setSql] = useState(() => localStorage.getItem('dbx.sql') || initialSql);
  const [selectedTable, setSelectedTable] = useState('Students');
  const [toast, setToast] = useState<{ text: string; error?: boolean } | null>(null);
  const [seedBusy, setSeedBusy] = useState(false);
  const hosted = data?.deployment?.mode === 'hosted';
  const sequence = useRef(0);
  const navigate = useCallback((next: Page) => { setPage(next); location.hash = encodeURIComponent(next); setMobileOpen(false); }, []);
  const notify = useCallback((text: string, error = false) => setToast({ text, error }), []);
  const refresh = useCallback(async () => {
    const request = ++sequence.current;
    try { const [overview, catalog] = await Promise.all([api<OverviewData>('overview'), api<{ tables: Table[] }>('tables')]); if (request !== sequence.current) return; if (!Array.isArray(catalog.tables) || !overview.cache) throw new Error('The C engine returned an invalid response. Reload to restore the saved database.'); setData(overview); setTables(catalog.tables); setOnline(true); setError(''); }
    catch (e) { if (request !== sequence.current) return; setOnline(false); setError((e as Error).message); }
  }, []);
  useEffect(() => { void refresh(); const timer = setInterval(refresh, 15000); return () => clearInterval(timer); }, [refresh]);
  useEffect(() => { document.documentElement.dataset.theme = theme; localStorage.setItem('dbx.theme', theme); }, [theme]);
  useEffect(() => { document.documentElement.dataset.reducedMotion = String(reduced); localStorage.setItem('dbx.reducedMotion', String(reduced)); }, [reduced]);
  useEffect(() => { localStorage.setItem('dbx.sql', sql); }, [sql]);
  useEffect(() => { window.scrollTo(0, 0); }, [page]);
  useEffect(() => { const onHash = () => setPage(getPage()); window.addEventListener('hashchange', onHash); return () => window.removeEventListener('hashchange', onHash); }, []);
  useEffect(() => { const handler = (e: KeyboardEvent) => { if ((e.ctrlKey || e.metaKey) && e.key.toLowerCase() === 'k') { e.preventDefault(); setSearchOpen(v => !v); } }; window.addEventListener('keydown', handler); return () => window.removeEventListener('keydown', handler); }, []);
  const openEditor = useCallback((query: string) => { setSql(query); navigate('SQL Editor'); }, [navigate]);
  const loadSample = useCallback(async () => { setSeedBusy(true); try { const result = await api<{ ok: boolean; error?: string; message: string }>('seed', {}); if (!result.ok) throw new Error(result.error); await refresh(); notify(result.message); } catch (e) { notify((e as Error).message, true); } finally { setSeedBusy(false); } }, [notify, refresh]);
  const searchResults = navigation.filter(n => n.name.toLowerCase().includes(search.toLowerCase()));
  return <div className={`app ${collapsed ? 'sidebar-collapsed' : ''}`}>
    {mobileOpen && <div className="mobile-shade" onClick={() => setMobileOpen(false)} />}
    <aside className={`sidebar ${mobileOpen ? 'mobile-open' : ''}`}>
      <button className="brand" onClick={() => navigate('Overview')} aria-label="DBX overview"><span className="brand-mark"><Database size={23} strokeWidth={2.4} /></span><span className="brand-word">dbx<span className="brand-period">.</span></span><Badge>{browserMode ? 'BROWSER' : hosted ? 'HOSTED' : 'LOCAL'}</Badge></button>
      <button className="workspace-select" onClick={() => navigate('Settings')} title="Project settings"><span className="workspace-avatar">D</span><span className="workspace-info"><strong>{projectName}</strong><small>Personal workspace</small></span><ChevronDown size={14} /></button>
      <nav aria-label="Main navigation">{navigation.map(({ name, icon: Icon, group }) => <div key={name}>{group && <div className="nav-label">{group}</div>}<button aria-label={name} aria-current={page === name ? 'page' : undefined} title={name} className={`nav-item ${page === name ? 'active' : ''}`} onClick={() => navigate(name)}><Icon size={18} /><span>{name}</span>{name === 'Tables' && tables.length > 0 && <small>{tables.length}</small>}{name === 'SQL Editor' && <kbd>SQL</kbd>}</button></div>)}</nav>
      <div className="sidebar-bottom"><div className="local-card"><span className={`status-dot ${online ? '' : 'offline'}`} /><div><strong>{online ? 'Engine connected' : 'Connecting to engine'}</strong><small>C17 · {browserMode ? 'WebAssembly' : hosted ? 'hosted' : 'localhost'}</small></div></div><div className="sidebar-tools"><button onClick={() => setHelpOpen(true)} title="Quick guide"><CircleHelp size={17} /><span>Quick guide</span></button><button onClick={() => setCollapsed(v => !v)} title={collapsed ? 'Expand sidebar' : 'Collapse sidebar'} aria-label={collapsed ? 'Expand sidebar' : 'Collapse sidebar'}>{collapsed ? <PanelLeftOpen size={17} /> : <PanelLeftClose size={17} />}</button></div></div>
    </aside>
    <div className="workspace"><header className="topbar"><div className="breadcrumb"><button className="icon-button mobile-toggle" aria-label="Open navigation" onClick={() => setMobileOpen(true)}><Menu size={20} /></button><Folder size={16} /><span>{projectName}</span><ChevronRight size={14} /><strong>{page}</strong></div><div className="topbar-actions"><Badge tone={online ? 'green' : 'red'}><span className={`status-dot ${online ? '' : 'offline'}`} />{online ? 'Connected' : 'Offline'}</Badge><span className="topbar-divider" /><button aria-label="Search pages and tables" className="search-trigger" onClick={() => { setSearch(''); setSearchOpen(true); }}><Search size={16} /><span>Search anything…</span><kbd>⌃ K</kbd></button><button className="icon-button" onClick={() => setTheme(v => v === 'dark' ? 'light' : 'dark')} title="Toggle theme" aria-label="Toggle theme">{theme === 'dark' ? <Sun size={18} /> : <Moon size={18} />}</button><button className="profile-avatar" onClick={() => navigate('Settings')} title="Project settings">D</button></div></header>
      <main className="main" id="main-content">
        {browserMode && <div className="browser-notice"><Database size={16} /><span><strong>Your own browser database.</strong> Sample data is ready to explore. Changes stay on this device and are not shared with other visitors.</span></div>}
        {error && browserMode && <Button onClick={async () => { try { const backup = await api<{backup:unknown}>('backup'); download('dbx-original-backup.json', JSON.stringify(backup.backup,null,2),'application/json'); } catch(e) { notify((e as Error).message,true); } }}>Download original backup</Button>}
        {error && <ErrorBox message={`Engine connection: ${error}${data ? ' Displayed metrics are from the last successful refresh.' : ''}`} retry={refresh} />}
        {page === 'Overview' && <Overview data={data} tables={tables} navigate={navigate} openEditor={openEditor} refresh={refresh} loadSample={loadSample} seedBusy={seedBusy} />}
        {page === 'SQL Editor' && <Editor sql={sql} setSql={setSql} tables={tables} refresh={refresh} notify={notify} online={online} loadSample={loadSample} seedBusy={seedBusy} />}
        {page === 'Tables' && <Tables tables={tables} selectedTable={selectedTable} setSelectedTable={setSelectedTable} openEditor={openEditor} refresh={refresh} notify={notify} loadSample={loadSample} seedBusy={seedBusy} />}
        {page === 'Data Structures' && <Structures tables={tables} refreshKey={data?.revision || 0} openEditor={openEditor} loadSample={loadSample} seedBusy={seedBusy} />}
        {page === 'Advanced Lab' && <AdvancedLab refresh={refresh} notify={notify} />}
        {page === 'Query History' && <HistoryPage openEditor={openEditor} refreshKey={data?.historyCount || 0} notify={notify} />}
        {page === 'Performance' && <PerformancePage data={data} notify={notify} />}
        {page === 'Storage' && <StoragePage data={data} tables={tables} refresh={refresh} onTable={name => { setSelectedTable(name); navigate('Tables'); }} />}
        {page === 'Settings' && <SettingsPage data={data} theme={theme} setTheme={setTheme} reduced={reduced} setReduced={setReduced} projectName={projectName} saveProject={name => { setProjectName(name); localStorage.setItem('dbx.projectName', name); notify('Project preferences saved.'); }} notify={notify} />}
      </main>
      <footer className="footer"><span><span className={`status-dot ${online ? '' : 'offline'}`} />{online ? (browserMode ? 'Saved in this browser' : hosted ? 'Engine online' : 'All systems local') : 'Engine unavailable'}</span><span>Built on data structures. Powered by C.<span className="footer-version">DBX v2.1.0</span></span></footer>
    </div>
    {toast && <Toast text={toast.text} error={toast.error} onClose={() => setToast(null)} />}
    {searchOpen && <Modal title="Go to…" onClose={() => setSearchOpen(false)}><div className="command-input"><Search size={18} /><input autoFocus placeholder="Search pages or tables…" value={search} onChange={e => setSearch(e.target.value)} /></div><div className="command-results">{searchResults.map(({ name, icon: Icon }) => <button key={name} onClick={() => { navigate(name); setSearchOpen(false); }}><Icon size={18} /><span>{name}</span><ChevronRight size={15} /></button>)}{tables.filter(t => t.name.toLowerCase().includes(search.toLowerCase())).map(t => <button key={t.name} onClick={() => { setSelectedTable(t.name); navigate('Tables'); setSearchOpen(false); }}><Table2 size={18} /><span>{t.name}</span><Badge>TABLE</Badge></button>)}{!searchResults.length && !tables.some(t => t.name.toLowerCase().includes(search.toLowerCase())) && <p className="muted text-center">No matching pages or tables.</p>}</div><div className="modal-note"><Command size={14} /> Ctrl / ⌘ K to open · Esc to close</div></Modal>}
    {helpOpen && <Modal title="Your database workbench" onClose={() => setHelpOpen(false)}><div className="guide-content"><p>DBX sends your SQL to a real C17 database engine. {hosted ? 'Records are stored on the hosted server.' : browserMode ? 'C runs as WebAssembly. Data is saved only in this browser; each visitor has a separate database.' : 'Everything stays on this computer.'}</p><ol><li><strong>Start with data.</strong> {browserMode ? 'A 24-record Students dataset is included. Your changes stay in this browser. Clearing site data or using private browsing can remove them.' : 'Load the optional 24-record Students dataset from Overview, or create a table in the SQL Editor.'}</li><li><strong>Run a query.</strong> Use Ctrl / ⌘ Enter in the editor. Try exact, range, and prefix searches to see different indexes.</li><li><strong>Look inside.</strong> Data Structures shows snapshots from the engine. Performance runs isolated, measured benchmarks.</li></ol><div className="info-box">Supported types: INT, REAL, TEXT. One primary key per table. INNER JOIN and snapshot transactions are supported. Open Advanced Lab to explore plans, MVCC, WAL and pages.</div><Button variant="primary" onClick={() => { setHelpOpen(false); navigate('SQL Editor'); }}><Terminal size={16} />Open SQL Editor</Button></div></Modal>}
  </div>;
}
