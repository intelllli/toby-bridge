'use strict';
// Terminal en arrière-plan. Un PowerShell déjà démarré attend toujours la prochaine commande :
// on économise son temps de lancement à chaque appel. Une commande longue devient une tâche suivie.
const { spawn } = require('node:child_process');
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const MAX = 400000;
const WIN = process.platform === 'win32', MAC = process.platform === 'darwin';

const BOOT = [
  "$ProgressPreference='SilentlyContinue'",
  '$u=New-Object System.Text.UTF8Encoding $false; [Console]::OutputEncoding=$u; $OutputEncoding=$u',
  '$l=[Console]::In.ReadLine(); if($null -eq $l){exit 0}',
  '$j=ConvertFrom-Json ([Text.Encoding]::UTF8.GetString([Convert]::FromBase64String($l)))',
  'Set-Location -LiteralPath $j.cwd; $global:LASTEXITCODE=0',
  '$global:bad=0',
  // Les messages stderr des programmes (git, npm…) restent du texte ; seules les vraies erreurs PowerShell comptent comme échec
  'try { & ([ScriptBlock]::Create($j.c)) 2>&1 | ForEach-Object { if($_ -is [Management.Automation.ErrorRecord]){ if("$($_.FullyQualifiedErrorId)" -like "NativeCommandError*"){ "$_" } else { $global:bad=1; $_ } } else { $_ } } | Out-String -Stream -Width 220 | ForEach-Object { [Console]::Out.WriteLine($_) } } catch { [Console]::Error.WriteLine($_.Exception.Message); $global:bad=1 }',
  'if($global:LASTEXITCODE -eq 0 -and $global:bad){$global:LASTEXITCODE=1}',
  'exit $global:LASTEXITCODE'
].join('; ');

class Shell {
  constructor({ powershell } = {}) { this.ps = powershell || (WIN ? 'powershell.exe' : 'pwsh'); this.warm = null; this.jobs = new Map(); }
  prewarm() {
    if (MAC) return;                                                   // zsh démarre assez vite pour s'en passer
    if (this.warm) return;
    const p = spawn(this.ps, ['-NoLogo', '-NoProfile', '-NonInteractive', '-Command', BOOT], { windowsHide: true, stdio: ['pipe', 'pipe', 'pipe'] });
    p.stdin.on('error', () => {});
    const forget = () => { if (this.warm === p) this.warm = null; };
    p.on('error', forget); p.on('exit', forget);
    this.warm = p;
  }
  _spawn({ command, shell, cwd, exe, args }) {
    if (exe) {
      const real = resolveExe(exe);
      if (real && /\.(cmd|bat)$/i.test(real)) {
        // npm, npx, code… sont des .cmd : Node refuse de les lancer directement
        const q = (s) => "'" + String(s).replace(/'/g, "''") + "'";
        return this._spawn({ command: '& ' + [real, ...args].map(q).join(' '), cwd });
      }
      return spawn(real || exe, args, { cwd, windowsHide: true, stdio: ['ignore', 'pipe', 'pipe'] });
    }
    if (shell === 'cmd') return spawn(process.env.ComSpec || 'cmd.exe', ['/d', '/s', '/c', '"chcp 65001>nul & ' + command + '"'], { cwd, windowsHide: true, windowsVerbatimArguments: true, stdio: ['ignore', 'pipe', 'pipe'] });
    if (MAC) return spawn('/bin/zsh', ['-lc', command], { cwd, detached: true, stdio: ['ignore', 'pipe', 'pipe'] });
    this.prewarm();
    const p = this.warm; this.warm = null;
    p.removeAllListeners('exit'); p.removeAllListeners('error');
    p.stdin.end(Buffer.from(JSON.stringify({ c: command, cwd }), 'utf8').toString('base64') + '\n');
    setTimeout(() => this.prewarm(), 50);
    return p;
  }
  run(opts) {
    const id = 'j' + crypto.randomBytes(3).toString('hex');
    const job = { id, label: opts.command || [opts.exe, ...(opts.args || [])].join(' '), started: Date.now(), out: '', err: '', code: null, done: false, seen: 0, dropped: 0 };
    if (!fs.existsSync(opts.cwd)) return Promise.resolve({ ok: false, error: 'Dossier introuvable : ' + opts.cwd });
    let p; try { p = this._spawn(opts); } catch (e) { return Promise.resolve({ ok: false, error: e.message }); }
    job.proc = p; this.jobs.set(id, job);
    const dec = [new TextDecoder(), new TextDecoder()];
    p.stdout.on('data', (d) => { job.out += dec[0].decode(d, { stream: true }); if (job.out.length > MAX) { const cut = job.out.length - MAX; job.out = job.out.slice(cut); job.seen = Math.max(0, job.seen - cut); job.dropped += cut; } });
    p.stderr.on('data', (d) => { job.err = (job.err + dec[1].decode(d, { stream: true })).slice(-50000); });
    const end = new Promise((res) => {
      p.on('error', (e) => { job.err += e.code === 'ENOENT' ? 'Programme introuvable : ' + (opts.exe || this.ps) : e.message; job.code ??= -1; job.done = true; res(); });
      p.on('close', (c) => { job.code ??= c ?? -1; job.done = true; job.ended = Date.now(); res(); });
    });
    for (const [k, j] of this.jobs) if (this.jobs.size > 40 && j.done) this.jobs.delete(k);
    const wait = opts.background ? 300 : Math.min(110000, Math.max(200, opts.waitMs ?? 20000));
    let t; return Promise.race([end, new Promise((r) => { t = setTimeout(r, wait); })]).then(() => { clearTimeout(t); return this.report(job); });
  }
  report(job, tail) {
    const o = { ok: job.done ? job.code === 0 : true };
    if (job.done) o.code = job.code; else { o.running = true; o.jobId = job.id; }
    const full = tail ? job.out.slice(job.seen) : job.out; job.seen = job.out.length;
    o.stdout = full.length > 60000 ? full.slice(0, 20000) + '\n… [' + (full.length - 60000) + ' caractères coupés] …\n' + full.slice(-40000) : full;
    if (job.err) o.stderr = job.err.slice(-20000);
    o.ms = (job.ended || Date.now()) - job.started;
    return o;
  }
  async job({ id, action, waitMs }) {
    if (!id) return { ok: true, jobs: [...this.jobs.values()].map((j) => ({ id: j.id, command: j.label.slice(0, 120), running: !j.done, code: j.code, ms: (j.ended || Date.now()) - j.started })) };
    const j = this.jobs.get(id); if (!j) return { ok: false, error: 'Tâche inconnue : ' + id };
    if (action === 'stop') { this.kill(j); await new Promise((r) => setTimeout(r, 250)); return { ok: true, stopped: id }; }
    const end = Date.now() + Math.min(60000, waitMs || 0);
    while (!j.done && Date.now() < end && j.out.length === j.seen) await new Promise((r) => setTimeout(r, 60));
    return this.report(j, true);
  }
  kill(j) { if (j.done) return; if (WIN) spawn('taskkill', ['/PID', String(j.proc.pid), '/T', '/F'], { windowsHide: true, stdio: 'ignore' }).on('error', () => {}); else { try { process.kill(-j.proc.pid, 'SIGKILL'); } catch { j.proc.kill('SIGKILL'); } } }
  stopAll() { for (const j of this.jobs.values()) this.kill(j); }
  close() { this.stopAll(); if (this.warm) this.warm.kill(); }
}
function resolveExe(name) {
  if (/[\\/]/.test(name)) return fs.existsSync(name) ? name : null;
  const ext = WIN ? (path.extname(name) ? [''] : (process.env.PATHEXT || '.COM;.EXE;.BAT;.CMD').split(';')) : [''];
  for (const d of (process.env.PATH || process.env.Path || '').split(path.delimiter)) for (const e of ext) { const f = d && path.join(d, name + e); try { if (f && fs.statSync(f).isFile()) return f; } catch {} }
  return null;
}
module.exports = { Shell, resolveExe };
