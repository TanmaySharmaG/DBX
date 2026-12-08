import { spawn } from 'node:child_process';
import { createInterface } from 'node:readline';
import path from 'node:path';

export class EngineClient {
  pending = new Map();
  sequence = 0;
  alive = true;
  stderr = '';
  constructor(root, dataDirectory) {
    this.child = spawn(path.join(root, 'build', process.platform === 'win32' ? 'dbx.exe' : 'dbx'), [dataDirectory], { cwd: root, windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] });
    this.lines = createInterface({ input: this.child.stdout });
    this.lines.on('line', line => {
      try {
        const response = JSON.parse(line);
        const pending = this.pending.get(response.id);
        if (pending) { clearTimeout(pending.timer); this.pending.delete(response.id); pending.resolve(response); }
      } catch { this.fail(new Error('Malformed response from C++ engine.')); }
    });
    this.child.stderr.on('data', data => { this.stderr = (this.stderr + data.toString()).slice(-4000); });
    this.child.on('error', error => this.fail(error));
    this.child.on('exit', code => this.fail(new Error(this.stderr || `C++ engine exited (${code}). Restart DBX to reconnect.`)));
  }
  fail(error) {
    this.alive = false;
    for (const p of this.pending.values()) { clearTimeout(p.timer); p.reject(error); }
    this.pending.clear();
  }
  request(payload, timeout = 30000) {
    if (!this.alive) return Promise.reject(new Error(this.stderr || 'C++ engine is offline. Restart the server.'));
    if (this.pending.size > 50) return Promise.reject(new Error('Engine is busy. Try again in a moment.'));
    const id = ++this.sequence;
    return new Promise((resolve, reject) => {
      const timer = setTimeout(() => {
        // A timed-out mutation must never keep running behind an apparently failed response.
        this.fail(new Error('Engine timed out; it has been stopped. Check storage and history before retrying.'));
        this.child.kill();
      }, timeout);
      this.pending.set(id, { resolve, reject, timer });
      this.child.stdin.write(JSON.stringify({ ...payload, id }) + '\n', error => { if (error) this.fail(error); });
    });
  }
  close() { this.child.stdin.end(); }
}
