'use strict';
// macOS : le moteur C++ gère l'accessibilité ; lancement et captures passent par les outils du système.
const { execFile } = require('node:child_process');
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const { Engine } = require('./engine');
const run = (cmd, args, t = 15000) => new Promise((res) => execFile(cmd, args, { timeout: t, maxBuffer: 5e7 }, (e, out, err) => res({ ok: !e, out: String(out), err: String(err || e?.message || '') })));
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
const norm = (s) => String(s || '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase().trim();

class MacEngine extends Engine {
  constructor(...a) { super(...a); this.scale = new Map(); this.list = null; }
  async call(op, a = {}, t) {
    if (op === 'apps') return this.apps(a);
    if (op === 'launch') return this.launch(a);
    if (op === 'capture') return this.capture(a);
    if (op === 'clickAt' && !a.screen) {                               // coordonnées de la dernière capture → coordonnées d'écran
      const r = await super.call('rect', { window: a.window }); if (!r.ok) return r; const s = this.scale.get(r.window) || 1;
      return super.call('clickAt', { ...a, window: r.window, x: r.x + a.x / s, y: r.y + a.y / s }, t);
    }
    return super.call(op, a, t);
  }
  scan() {
    if (this.list) return this.list; const l = [];
    for (const d of ['/Applications', '/Applications/Utilities', '/System/Applications', '/System/Applications/Utilities', path.join(os.homedir(), 'Applications')]) try { for (const f of fs.readdirSync(d)) if (f.endsWith('.app')) l.push({ name: f.slice(0, -4), path: path.join(d, f) }); } catch {}
    setTimeout(() => (this.list = null), 60000).unref?.(); return (this.list = l);
  }
  apps({ query }) { const q = norm(query); const l = this.scan().map((x) => x.name).filter((n) => !q || norm(n).includes(q)); return { ok: true, apps: l, count: l.length }; }
  async launch({ app, args, file, front, newWindow, timeout = 12000 }) {
    const n = norm(app), target = file || args || '';
    if (!target && !newWindow) { const w = await super.call('wait', { window: app, timeout: 60 }); if (w.ok) { const l = await super.call('windows'); return { ok: true, already: true, window: l.windows?.find((x) => x.id === w.window), focusKept: true }; } if (w.code === 'no_permission') return w; }
    const hit = this.scan().map((x) => { const m = norm(x.name); return { x, s: m === n ? 100 : m.startsWith(n) ? 80 - (m.length - n.length) : (' ' + m).includes(' ' + n) ? 50 : 0 }; }).filter((h) => h.s > 0).sort((a, b) => b.s - a.s)[0]?.x;
    const before = new Set(((await super.call('windows')).windows || []).map((w) => w.id));
    const home = front ? 0 : (await super.call('front')).pid, isPath = /^(\/|~|https?:)/.test(app), dest = isPath ? [app.replace(/^~/, os.homedir())] : ['-a', hit ? hit.path : app];
    const r = await run('/usr/bin/open', [...(front ? [] : ['-g']), ...(newWindow ? ['-n'] : []), ...dest, ...(target ? [target.replace(/^"|"$/g, '').replace(/^~/, os.homedir())] : hit?.name === 'TextEdit' ? ['--args', '-NSShowAppCentricOpenPanelInsteadOfUntitledFile', 'NO'] : [])]);   // -g : ouvre sans passer devant
    if (!r.ok) return { ok: false, code: 'launch', error: 'App introuvable ou lancement refusé : ' + app };
    if (home) await super.call('guard', { home, ms: timeout < 5000 ? timeout : 5000 });                        // certaines apps se mettent devant malgré -g : ta fenêtre revient
    const end = Date.now() + timeout;
    while (Date.now() < end) { const l = await super.call('windows'); if (l.code === 'no_permission') return { ok: true, launched: app, note: l.error }; const w = l.windows?.find((x) => !before.has(x.id)); if (w) return { ok: true, launched: hit?.name || app, window: w, focusKept: await this.kept(home) }; await sleep(80); }
    return { ok: true, launched: hit?.name || app, note: 'Lancé, mais aucune nouvelle fenêtre détectée.' };
  }
  // L'app vient de s'ouvrir : le temps que ta fenêtre soit revenue devant
  async kept(home) { if (!home) return false; for (let i = 0; i < 16; i++) { if ((await super.call('front')).pid === home) return true; await sleep(50); } return false; }
  async capture({ window, monitor, maxWidth = 1280, quality = 70 }) {
    const f = path.join(os.tmpdir(), 'toby-' + process.pid + '-' + Date.now() + '.jpg'); let r = null;
    if (window !== undefined) { r = await super.call('rect', { window }); if (!r.ok) return r; if (r.window & 0x40000000) return { ok: false, error: 'Fenêtre non capturable.' }; }
    const c = await run('/usr/sbin/screencapture', ['-x', '-o', '-t', 'jpg', ...(r ? ['-l' + r.window] : monitor ? ['-D' + monitor] : ['-m']), f]);
    try {
      if (!c.ok || !fs.existsSync(f)) return { ok: false, code: 'no_permission', error: 'Capture refusée : autorise Toby Bridge dans Réglages Système > Confidentialité et sécurité > Enregistrement de l’écran.' };
      await run('/usr/bin/sips', ['-Z', String(maxWidth), '-s', 'formatOptions', String(quality), f]); const b = fs.readFileSync(f), d = jpegSize(b); if (r && d) this.scale.set(r.window, d.width / r.width);
      return { ok: true, format: 'jpeg', base64: b.toString('base64'), ...d, scale: r && d ? d.width / r.width : 1, origin: { x: 0, y: 0 }, ...(r ? { window: r.window, title: r.title } : {}) };
    } finally { fs.rm(f, () => {}); }
  }
}
function jpegSize(b) { for (let i = 2; i + 9 < b.length;) { if (b[i] !== 0xff) { i++; continue; } const m = b[i + 1]; if (m >= 0xc0 && m <= 0xcf && ![0xc4, 0xc8, 0xcc].includes(m)) return { height: b.readUInt16BE(i + 5), width: b.readUInt16BE(i + 7) }; i += 2 + b.readUInt16BE(i + 2); } return null; }
module.exports = { MacEngine, jpegSize };
