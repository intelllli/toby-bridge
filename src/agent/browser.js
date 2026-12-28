'use strict';
// Navigateur de Toby : un vrai Chromium (celui d'Electron), caché, avec sa propre session persistante.
// Rien ne passe devant l'utilisateur ; il peut l'afficher à tout moment pour regarder ou se connecter.
const { BrowserWindow, WebContentsView, session, app } = require('electron');
const path = require('node:path');
const fs = require('node:fs');
const BAR = 104, FOOT = 24, EDGE = 4;
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

// ---- exécuté dans la page, monde isolé ----
function pageAgent() {
  if (globalThis.__toby) return;
  const T = (globalThis.__toby = { n: 0, refs: new Map() });
  const norm = (s) => String(s || '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase().replace(/\s+/g, ' ').trim();
  const clip = (s, n) => { s = String(s || '').replace(/\s+/g, ' ').trim(); return s.length > n ? s.slice(0, n) + '…' : s; };
  const SEL = 'a[href],button,input:not([type=hidden]),textarea,select,summary,[contenteditable=""],[contenteditable=true],[role=button],[role=link],[role=tab],[role=menuitem],[role=option],[role=checkbox],[role=radio],[role=switch],[role=combobox],[role=textbox],[role=searchbox],[role=treeitem],[onclick],h1,h2,h3';
  const all = (root, out = []) => {
    for (const e of root.querySelectorAll('*')) {
      if (e.matches(SEL)) out.push(e);
      if (e.shadowRoot) all(e.shadowRoot, out);
      if (e.tagName === 'IFRAME') try { if (e.contentDocument) all(e.contentDocument, out); } catch {}
    }
    return out;
  };
  const seen = (e) => { const r = e.getBoundingClientRect(); if (r.width < 2 || r.height < 2) return false; const v = e.ownerDocument.defaultView.getComputedStyle(e); return v.visibility !== 'hidden' && v.display !== 'none' && !e.closest('[aria-hidden=true],[inert]') && +v.opacity !== 0; };
  const label = (e) => {
    const by = e.getAttribute('aria-labelledby'); let s = e.getAttribute('aria-label') || (by && by.split(/\s+/).map((i) => e.ownerDocument.getElementById(i)?.innerText || '').join(' '));
    if (!s && e.labels?.length) s = [...e.labels].map((l) => l.innerText).join(' ');
    if (!s && e.tagName === 'INPUT' && /submit|button|reset/.test(e.type)) s = e.value;
    if (!s && !/^(INPUT|TEXTAREA|SELECT)$/.test(e.tagName)) s = e.innerText;
    return clip(s || e.getAttribute('placeholder') || e.title || e.querySelector?.('img[alt]')?.alt || e.name || '', 100);
  };
  const role = (e) => { const r = e.getAttribute('role'); if (r) return r; const t = e.tagName; if (t === 'A') return 'link'; if (t === 'SELECT') return 'select'; if (t === 'TEXTAREA' || e.isContentEditable) return 'edit'; if (t === 'INPUT') return /submit|button|reset|image/.test(e.type) ? 'button' : /checkbox|radio/.test(e.type) ? e.type : 'edit'; return /^H\d$/.test(t) ? 'titre' : 'button'; };
  T.line = (e) => {
    let id = null; for (const [k, w] of T.refs) if (w.deref() === e) { id = k; break; }
    if (!id) { id = 'w' + ++T.n; T.refs.set(id, new WeakRef(e)); }
    let s = id + ' ' + role(e) + ' "' + label(e) + '"';
    if (e.type === 'password') s += ' (mot de passe)';
    else if (/checkbox|radio/.test(e.type)) s += e.checked ? ' [x]' : ' [ ]';
    else if (e.tagName === 'SELECT') s += ' ="' + clip(e.selectedOptions[0]?.text, 40) + '"';
    else if (typeof e.value === 'string' && e.value && role(e) === 'edit') s += ' ="' + clip(e.value, 60) + '"';
    if (e.disabled) s += ' (désactivé)'; if (e.getAttribute('aria-expanded')) s += e.getAttribute('aria-expanded') === 'true' ? ' (déplié)' : ' (replié)';
    return s;
  };
  T.snapshot = (limit) => {
    if (T.refs.size > 4000) T.refs.clear();
    const known = new Map([...T.refs].map(([k, w]) => [w.deref(), k])); const out = []; let more = 0;
    for (const e of all(document)) { if (!seen(e) || (e.closest('a,button') !== e && e.closest('a[href],button') && e.matches('[role],[onclick],h1,h2,h3'))) continue; const l = label(e); if (!l && role(e) !== 'edit') continue; if (out.length >= limit) { more++; continue; } if (!known.has(e)) { const id = 'w' + ++T.n; T.refs.set(id, new WeakRef(e)); } out.push(T.line(e)); }
    return { url: location.href, title: document.title, tree: out.join('\n'), ...(more ? { more } : {}), scroll: Math.round((100 * scrollY) / Math.max(1, document.documentElement.scrollHeight - innerHeight)) };
  };
  T.find = (q, edit) => {
    if (/^w\d+$/i.test(q)) { const e = T.refs.get(q.toLowerCase())?.deref(); return e?.isConnected ? e : null; }
    const n = norm(q); let best = null, bs = 0;
    for (const e of all(document)) {
      const ed = role(e) === 'edit' || role(e) === 'searchbox' || role(e) === 'textbox' || role(e) === 'combobox' || role(e) === 'select'; if (edit && !ed) continue; if (!seen(e)) continue;
      const l = norm(label(e)), p = norm(e.placeholder); let s = l === n || p === n ? 100 : l.startsWith(n) ? 80 - Math.min(20, l.length - n.length) : l.includes(n) || (p && p.includes(n)) ? 50 - Math.min(20, l.length - n.length) : 0;
      if (s && e.disabled) s -= 25; if (s && role(e) === 'titre') s -= 30; if (s > bs) { bs = s; best = e; }
    }
    return best;
  };
  T.locate = (q, edit) => {
    const e = T.find(q, edit); if (!e) return { error: 'Introuvable sur la page : « ' + q + ' »' }; if (e.disabled) return { error: 'Élément désactivé : ' + label(e) };
    e.scrollIntoView({ block: 'center', inline: 'center', behavior: 'instant' });
    let r = e.getBoundingClientRect(), x = r.left + r.width / 2, y = r.top + r.height / 2, w = e.ownerDocument.defaultView; const top = e.getRootNode().elementFromPoint?.(x, y);
    while (w !== window && w.frameElement) { const f = w.frameElement.getBoundingClientRect(); x += f.left; y += f.top; w = w.parent; }
    T.cur = e; return { x, y, name: label(e), role: role(e), password: e.type === 'password', clear: !!top && (top === e || e.contains(top) || top.contains(e)), select: e.tagName === 'SELECT' };
  };
  T.focus = () => { const e = T.cur; e.focus(); if (e.isContentEditable) { const s = e.ownerDocument.getSelection(); s.selectAllChildren(e); } else e.select?.(); return e.ownerDocument.activeElement === e || e.contains(e.ownerDocument.activeElement); };
  T.value = () => (T.cur.isContentEditable ? T.cur.innerText : T.cur.value) || '';
  T.pick = (t) => { const o = [...T.cur.options].find((o) => norm(o.text) === norm(t)) || [...T.cur.options].find((o) => norm(o.text).includes(norm(t))); if (!o) return { error: 'Option introuvable. Choix : ' + [...T.cur.options].map((o) => o.text).slice(0, 20).join(', ') }; T.cur.value = o.value; for (const k of ['input', 'change']) T.cur.dispatchEvent(new Event(k, { bubbles: true })); return { picked: o.text }; };
  T.quiet = (idle, max) => new Promise((done) => { const t0 = performance.now(); let last = t0; const o = new MutationObserver(() => (last = performance.now())); o.observe(document, { subtree: true, childList: true, attributes: true, characterData: true }); const i = setInterval(() => { const n = performance.now(); if ((n - last > idle && document.readyState !== 'loading') || n - t0 > max) { clearInterval(i); o.disconnect(); done(); } }, 20); });
}
const INJECT = '(' + pageAgent + ')();';

class TobyBrowser {
  constructor({ uiDir, preload, onEvent, icon }) { Object.assign(this, { uiDir, preload, onEvent, icon, win: null, view: null, chain: Promise.resolve(), dialogs: [] }); }
  async ensure() {
    if (this.win && !this.win.isDestroyed()) return;
    const ses = session.fromPartition('persist:toby-web');
    ses.setPermissionRequestHandler((_w, _p, cb) => cb(false)); ses.setPermissionCheckHandler(() => false);
    ses.removeAllListeners('will-download');
    ses.on('will-download', (_e, item) => {
      const dir = app.getPath('downloads'), base = path.basename(item.getFilename()) || 'fichier', x = path.extname(base); let f = path.join(dir, base);
      for (let i = 1; fs.existsSync(f); i++) f = path.join(dir, base.slice(0, base.length - x.length) + ' (' + i + ')' + x);
      item.setSavePath(f); item.once('done', (_e2, st) => { this.dialogs.push(st === 'completed' ? 'Téléchargé : ' + f : 'Téléchargement échoué'); this.onEvent?.('download', f, st); });
    });
    this.win = new BrowserWindow({ width: 1240, height: 860, minWidth: 640, minHeight: 420, show: false, frame: false, backgroundColor: '#c0c0c0', title: 'Navigateur de Toby', icon: this.icon, roundedCorners: false, webPreferences: { preload: this.preload, contextIsolation: true, sandbox: true } });
    this.view = new WebContentsView({ webPreferences: { session: ses, contextIsolation: true, sandbox: true, nodeIntegration: false, backgroundThrottling: false, disableDialogs: true } });
    this.win.contentView.addChildView(this.view);
    const fit = () => { const [w, h] = this.win.getContentSize(); this.view.setBounds({ x: EDGE, y: BAR, width: Math.max(50, w - EDGE * 2), height: Math.max(50, h - BAR - FOOT) }); };
    fit(); this.win.on('resize', fit);
    this.win.on('close', (e) => { if (!this.quitting) { e.preventDefault(); this.win.hide(); } });
    this.win.loadFile(path.join(this.uiDir, 'navigator.html'));
    const wc = this.wc = this.view.webContents;
    wc.setWindowOpenHandler(({ url }) => { if (/^https?:/i.test(url)) setImmediate(() => wc.loadURL(url).catch(() => {})); return { action: 'deny' }; });
    for (const ev of ['will-navigate', 'will-redirect']) wc.on(ev, (e) => { if (!/^(https?|about|blob|data):/i.test(e.url)) e.preventDefault(); });
    wc.on('will-prevent-unload', (e) => e.preventDefault());
    const push = () => { if (!this.win.isDestroyed()) this.win.webContents.send('nav', { url: wc.getURL(), title: wc.getTitle(), loading: wc.isLoading(), back: wc.navigationHistory.canGoBack(), forward: wc.navigationHistory.canGoForward() }); };
    for (const ev of ['did-navigate', 'did-navigate-in-page', 'page-title-updated', 'did-start-loading', 'did-stop-loading']) wc.on(ev, push);
    this.win.webContents.on('did-finish-load', push); this.push = push;
    wc.on('render-process-gone', () => { this.dialogs.push('La page a planté et a été rechargée.'); setTimeout(() => wc.reload(), 200); });
    await wc.loadURL('about:blank');
    wc.debugger.attach('1.3');
    wc.debugger.on('message', (_e, m, p) => {
      // alert/confirm n'apparaissent jamais devant l'utilisateur : fermés et signalés à Toby
      if (m === 'Page.javascriptDialogOpening') { const accept = p.type === 'alert' || p.type === 'beforeunload' || !!this.accept; this.dialogs.push((accept ? 'Accepté' : 'Refusé') + ' (' + p.type + ') : ' + p.message.slice(0, 200)); this.cdp('Page.handleJavaScriptDialog', { accept }).catch(() => {}); }
    });
    await this.cdp('Page.enable'); await this.cdp('Emulation.setFocusEmulationEnabled', { enabled: true });
  }
  cdp(m, p) { return this.wc.debugger.sendCommand(m, p); }
  js(code) { return this.wc.executeJavaScriptInIsolatedWorld(990, [{ code: INJECT + code }]); }
  async settle(max = 2500) {
    const end = Date.now() + max; await sleep(30);
    while (this.wc.isLoadingMainFrame() && Date.now() < end + 6000) await sleep(25);
    try { await Promise.race([this.js(`__toby.quiet(120,${Math.max(200, end - Date.now())})`), sleep(max + 300)]); } catch {}
  }
  async state(limit = 120) { let s; try { s = await this.js(`__toby.snapshot(${limit})`); } catch { await this.settle(); s = await this.js(`__toby.snapshot(${limit})`); } if (this.dialogs.length) s.events = this.dialogs.splice(0); return { ok: true, ...s }; }
  // Une seule file : les actions web ne se marchent jamais dessus
  run(a) { const r = this.chain.then(() => this.exec(a), () => this.exec(a)); this.chain = r.catch(() => {}); return r; }
  async load(url) {
    let u = String(url || '').trim(); if (!/^[a-z][a-z0-9+.-]*:/i.test(u)) u = /^[^\s]+\.[^\s]{2,}/.test(u) ? 'https://' + u : 'https://www.google.com/search?q=' + encodeURIComponent(u);
    if (!/^https?:\/\//i.test(u)) return 'Seules les adresses http et https sont acceptées.';
    let err; await Promise.race([this.wc.loadURL(u).catch((e) => { if (e.code !== 'ERR_ABORTED') err = 'Chargement impossible : ' + (e.code || e.message); }), sleep(20000), new Promise((r) => this.wc.once('dom-ready', r))]); return err;
  }
  async exec(a) {
    await this.ensure(); const lim = Math.min(400, a.limit || 120), q = JSON.stringify(String(a.target ?? '')); this.accept = a.acceptDialogs === true;
    const hit = async (edit) => { const end = Date.now() + (a.timeout ?? 3000); for (;;) { let r; try { r = await this.js(`__toby.locate(${q},${!!edit})`); } catch { r = { error: 'Page en cours de chargement' }; } if (!r.error || Date.now() > end) return r; await sleep(60); } };
    switch (a.op) {
      case 'open': { const e = await this.load(a.url); if (e) return { ok: false, error: e }; await this.settle(); return this.state(lim); }
      case 'snapshot': return this.state(lim);
      case 'click': {
        const r = await hit(); if (r.error) return { ok: false, error: r.error, state: await this.state(40) };
        if (r.clear) { const m = { x: r.x, y: r.y, button: 'left', clickCount: 1 }; await this.cdp('Input.dispatchMouseEvent', { type: 'mouseMoved', x: r.x, y: r.y }); await this.cdp('Input.dispatchMouseEvent', { type: 'mousePressed', ...m }); await this.cdp('Input.dispatchMouseEvent', { type: 'mouseReleased', ...m }); }
        else await this.js('__toby.cur.click()');
        await this.settle(); return { clicked: r.name, ...(await this.state(lim)) };
      }
      case 'type': {
        const r = await hit(true); if (r.error) return { ok: false, error: r.error, state: await this.state(40) };
        if (r.password) return { ok: false, code: 'password', error: 'Champ mot de passe : c’est à l’utilisateur de le remplir. Utilise op "show" pour lui afficher la page.' };
        if (r.select) { const s = await this.js(`__toby.pick(${JSON.stringify(String(a.text))})`); return s.error ? { ok: false, ...s } : { ...s, ...(await this.state(lim)) }; }
        const text = String(a.text ?? ''); await this.js('__toby.focus()'); text ? await this.cdp('Input.insertText', { text }) : await this.press('Delete');
        const v = await this.js('__toby.value()'); const n = (s) => s.replace(/\s+/g, ''); const verified = n(v).includes(n(text));
        if (a.submit) await this.press('Enter'); await this.settle(a.submit ? 3000 : 500); return { typed: r.name, verified, ...(await this.state(lim)) };
      }
      case 'select': { const r = await hit(true); if (r.error) return { ok: false, error: r.error }; const s = await this.js(`__toby.pick(${JSON.stringify(String(a.text))})`); if (s.error) return { ok: false, ...s }; await this.settle(600); return { ...s, ...(await this.state(lim)) }; }
      case 'key': await this.press(a.keys || a.key || 'Enter'); await this.settle(1500); return this.state(lim);
      case 'scroll': await this.js(`scrollBy({top:innerHeight*${a.direction === 'up' ? -0.85 : 0.85},behavior:'instant'})`); await this.settle(800); return this.state(lim);
      case 'back': if (this.wc.navigationHistory.canGoBack()) this.wc.navigationHistory.goBack(); await this.settle(); return this.state(lim);
      case 'read': { const t = await this.js(`({url:location.href,title:document.title,text:(document.querySelector('main,article')?.innerText?.length>400?document.querySelector('main,article'):document.body).innerText})`); const max = a.max || 20000; return { ok: true, url: t.url, title: t.title, text: t.text.slice(0, max), truncated: t.text.length > max }; }
      case 'screenshot': { const i = await Promise.race([this.wc.capturePage(undefined, { stayHidden: true, stayAwake: true }), sleep(4000)]); return i && !i.isEmpty() ? { ok: true, format: 'jpeg', mimeType: 'image/jpeg', base64: i.toJPEG(70).toString('base64'), url: this.wc.getURL() } : { ok: false, error: 'Capture impossible tant que le navigateur est caché : utilise read ou snapshot.' }; }
      case 'show': this.show(false); return { ok: true, shown: true, note: 'Affiché sans prendre le focus.' };
      case 'hide': this.win.hide(); return { ok: true, shown: false };
      default: return { ok: false, error: 'op inconnue : ' + a.op };
    }
  }
  async press(k) {
    const K = { enter: ['Enter', 13, '\r'], tab: ['Tab', 9], escape: ['Escape', 27], esc: ['Escape', 27], delete: ['Delete', 46], backspace: ['Backspace', 8], up: ['ArrowUp', 38], down: ['ArrowDown', 40], left: ['ArrowLeft', 37], right: ['ArrowRight', 39], pagedown: ['PageDown', 34], pageup: ['PageUp', 33], home: ['Home', 36], end: ['End', 35], space: [' ', 32, ' '] };
    const p = String(k).toLowerCase().split('+').map((s) => s.trim()), last = p.pop() || '+'; const modifiers = (p.includes('alt') ? 1 : 0) | (p.includes('ctrl') ? 2 : 0) | (p.includes('shift') || p.includes('maj') ? 8 : 0);
    const [key, code, text] = K[last] || [last, last.toUpperCase().charCodeAt(0), modifiers & 3 ? undefined : last]; const e = { key, code: key.length > 1 ? key : 'Key' + key.toUpperCase(), windowsVirtualKeyCode: code, modifiers };
    await this.cdp('Input.dispatchKeyEvent', { type: text ? 'keyDown' : 'rawKeyDown', ...e, ...(text ? { text } : {}) }); await this.cdp('Input.dispatchKeyEvent', { type: 'keyUp', ...e });
  }
  async show(focus = true) { await this.ensure(); if (!this.wc.getURL() || this.wc.getURL() === 'about:blank') this.push?.(); focus ? (this.win.show(), this.win.focus()) : this.win.showInactive(); }
  async nav(cmd, arg) { await this.ensure(); const h = this.wc.navigationHistory; if (cmd === 'go') this.load(arg); else if (cmd === 'back') h.canGoBack() && h.goBack(); else if (cmd === 'forward') h.canGoForward() && h.goForward(); else if (cmd === 'reload') this.wc.reload(); else if (cmd === 'stop') this.wc.stop(); }
  dispose() { this.quitting = true; if (this.win && !this.win.isDestroyed()) this.win.destroy(); }
}
module.exports = { TobyBrowser };
