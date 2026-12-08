import { Component, type ReactNode } from 'react';
import { AlertTriangle, RefreshCw } from 'lucide-react';

export default class ErrorBoundary extends Component<{ children: ReactNode }, { failed: boolean }> {
  state = { failed: false };
  static getDerivedStateFromError() { return { failed: true }; }
  componentDidCatch(error: Error) { console.error('DBX rendering error:', error); }
  render() {
    if (!this.state.failed) return this.props.children;
    return <div className="app-error"><div className="empty-icon"><AlertTriangle size={25} /></div><h1>The workbench needs a refresh</h1><p>A view could not be rendered. Your persisted database is managed separately by the C++ engine.</p><button className="button primary" onClick={() => location.reload()}><RefreshCw size={15} />Reload workbench</button></div>;
  }
}
