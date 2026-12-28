'use strict';
// Client du moteur natif : un seul processus chaud, requêtes simultanées, relance automatique.
const { spawn } = require('node:child_process');
const { EventEmitter } = require('node:events');

class Engine extends EventEmitter {
  constructor(exe, { ownPids = [], launcher = null } = {}) {
    super();
    Object.assign(this, { exe, ownPids, launcher, id: 0, wait: new Map(), proc: null, ready: null, stopped: false, fails: 0 });
  }
  argv(extra) { return this.launcher ? [this.launcher, [this.exe, ...extra]] : [this.exe, extra]; }
  start() {
    if (this.ready) return this.ready;
    this.stopped = false;
    this.ready = new Promise((resolve, reject) => {
      const [cmd, args] = this.argv(this.ownPids.flatMap((p) => ['--own', String(p)]));
      const p = spawn(cmd, args, { windowsHide: true, stdio: ['pipe', 'pipe', 'ignore'] });
      this.proc = p;
      let chunks = [];
      p.stdin.on('error', () => {});
      p.stdout.on('data', (d) => {
        let i;
        while ((i = d.indexOf(10)) >= 0) {
          chunks.push(d.subarray(0, i)); d = d.subarray(i + 1);
          const line = Buffer.concat(chunks).toString('utf8'); chunks = [];
          let j; try { j = JSON.parse(line); } catch { continue; }
          if (j.event === 'ready') { this.fails = 0; this.info = j; resolve(j); this.emit('ready', j); } else if (j.event) this.emit(j.event, j);
          else { const w = this.wait.get(j.id); if (w) { this.wait.delete(j.id); clearTimeout(w.t); delete j.id; w.resolve(j); } }
        }
        if (d.length) chunks.push(d);
      });
      const down = (why) => {
        if (this.proc !== p) return;
        this.proc = null; this.ready = null;
        for (const w of this.wait.values()) { clearTimeout(w.t); w.resolve({ ok: false, code: 'engine_down', error: 'Moteur interrompu : ' + why }); }
        this.wait.clear();
        reject(new Error(why)); this.emit('down', why);
        if (!this.stopped) setTimeout(() => this.start().catch(() => {}), Math.min(15000, 300 * 2 ** this.fails++));
      };
      p.on('error', (e) => down(e.message));
      p.on('exit', (c) => down('arrêt, code ' + c));
    });
    this.ready.catch(() => {});
    return this.ready;
  }
  async call(op, args = {}, timeout = 45000) {
    try { await this.start(); } catch (e) { return { ok: false, code: 'engine_down', error: 'Moteur indisponible : ' + e.message }; }
    return new Promise((resolve) => {
      const id = ++this.id;
      const t = setTimeout(() => { this.wait.delete(id); resolve({ ok: false, code: 'timeout', error: 'Le moteur ne répond pas (app figée ?)' }); }, timeout);
      this.wait.set(id, { resolve, t });
      this.proc.stdin.write(JSON.stringify({ ...args, op, id }) + '\n');
    });
  }
  signal(op) { if (this.proc) this.proc.stdin.write(JSON.stringify({ op }) + '\n'); }
  stop() { this.stopped = true; if (this.proc) this.proc.kill(); }
}
module.exports = { Engine };
