// Toby Bridge 3 — Windows et macOS, zone de notification, sans droits administrateur.
const { app, Tray, BrowserWindow, ipcMain, safeStorage, nativeImage, clipboard, screen, globalShortcut, shell: osShell, net, Menu, systemPreferences } = require('electron');
const fs = require('node:fs');
const path = require('node:path');
const crypto = require('node:crypto');
const { Engine } = require('./agent/engine');
const { Shell } = require('./agent/shell');
const { Agent, VERSION, AUDIT } = require('./agent/tools');
const { Relay } = require('./agent/relay');
const cloud = require('./agent/cloudflare');
const { startServer } = require('./agent/server');
const { runSelfTest } = require('./agent/selftest');

const UI = path.join(__dirname, 'ui'), PRE = path.join(__dirname, 'preload.js');
const HOTKEY = 'Control+Alt+Space';
const MAC = process.platform === 'darwin';
const EXE = MAC ? 'toby-engine-mac' : 'toby-engine.exe';
const ENGINE = app.isPackaged ? path.join(process.resourcesPath, EXE) : path.join(__dirname, '../resources', EXE);
const S = { tray: null, main: null, menu: null, overlays: new Map(), relay: null, server: null, relayState: 'offline', relayInfo: '', engine: 'démarrage', log: [], hotkey: false, quitting: false };
let settings, engine, sh, agent, browser;

// ---------- réglages (même fichier et même jeton que la v2) ----------
const file = () => path.join(app.getPath('userData'), 'settings.json');
const DEFAULTS = { relayUrl: '', muse: 0, autostart: true, startMinimized: true, tokenEncrypted: '', mode: 'complet', askRisky: true, flash: true, overlay: true, web: false, seen: '' };
function load() { try { const s = JSON.parse(fs.readFileSync(file(), 'utf8')); return { ...DEFAULTS, ...s }; } catch { return { ...DEFAULTS }; } }
function save() { fs.mkdirSync(path.dirname(file()), { recursive: true }); const t = file() + '.tmp'; fs.writeFileSync(t, JSON.stringify(settings, null, 2)); fs.renameSync(t, file()); }
let sessionToken = '';
function token() {
  if (sessionToken) return sessionToken;
  const can = safeStorage.isEncryptionAvailable();
  if (settings.tokenEncrypted && can) try { return (sessionToken = safeStorage.decryptString(Buffer.from(settings.tokenEncrypted, 'base64'))); } catch {}
  sessionToken = crypto.randomUUID() + crypto.randomUUID();
  if (can) { settings.tokenEncrypted = safeStorage.encryptString(sessionToken).toString('base64'); save(); }
  return sessionToken;
}
// Les versions précédentes s'inscrivaient au démarrage sous un autre nom : on évite un double lancement
function cleanAutostart() { if (process.platform === 'win32' && app.isPackaged) for (const name of ['electron.app.toby-bridge', 'electron.app.Toby Bridge']) try { app.setLoginItemSettings({ openAtLogin: false, name }); } catch {} }
function autostart() { if (app.isPackaged) try { app.setLoginItemSettings({ openAtLogin: !!settings.autostart, args: settings.startMinimized ? ['--hidden'] : [] }); } catch {} }

// ---------- état partagé avec l'interface ----------
const wins = () => BrowserWindow.getAllWindows();
const cast = (ch, d) => { for (const w of [S.main, S.menu, S.wizard]) if (w && !w.isDestroyed()) w.webContents.send(ch, d); };
const pub = () => ({ version: VERSION, relayUrl: settings.relayUrl, autostart: settings.autostart, startMinimized: settings.startMinimized, mode: settings.mode, askRisky: settings.askRisky, flash: settings.flash, overlay: settings.overlay, web: settings.web, relay: S.relayState, relayInfo: S.relayInfo, engine: S.engine, paused: agent?.paused || false, calls: agent?.stats.calls || 0, lastMs: agent?.stats.lastMs ?? null, front: agent?.stats.front || 0, ghost: agent?.stats.ghost || 0, muse: settings.muse, mac: MAC, trusted: !MAC || systemPreferences.isTrustedAccessibilityClient(false), screen: !MAC || systemPreferences.getMediaAccessStatus('screen') === 'granted', hotkey: S.hotkey });
function refresh() {
  cast('state', pub());
  if (!S.tray) return;
  const st = agent.paused ? 'en pause' : !settings.relayUrl ? 'à configurer' : S.relayState === 'push' ? 'connecté, instantané' : S.relayState === 'poll' ? 'connecté, ancien relais' : 'hors ligne';
  S.tray.setToolTip('Toby Bridge — ' + st); S.tray.setImage(icon(agent.paused ? 'tray-off' : 'tray'));
}
const icon = (n) => { const i = nativeImage.createFromPath(path.join(UI, 'img', n + '-16.png')); i.addRepresentation({ scaleFactor: 2, buffer: fs.readFileSync(path.join(UI, 'img', n + '-32.png')) }); return i; };
function log(e) { if (e.state !== 'run') { S.log.push(e); if (S.log.length > 400) S.log.shift(); } cast('log', e); if (e.state !== 'run' && !e.depth) cast('state', pub()); }

// ---------- fenêtres ----------
const base = (o) => ({ frame: false, resizable: false, maximizable: false, fullscreenable: false, show: false, backgroundColor: '#c0c0c0', roundedCorners: false, icon: path.join(UI, 'img/icon-256.png'), ...o, webPreferences: { preload: PRE, contextIsolation: true, sandbox: true, nodeIntegration: false } });
function lock(w) { w.webContents.setWindowOpenHandler(() => ({ action: 'deny' })); w.webContents.on('will-navigate', (e) => e.preventDefault()); return w; }
function openMain() {
  if (S.main && !S.main.isDestroyed()) { S.main.show(); S.main.focus(); return; }
  S.main = lock(new BrowserWindow(base({ width: 520, height: 500, title: 'Toby Bridge' })));
  S.main.loadFile(path.join(UI, 'main.html')); S.main.once('ready-to-show', () => S.main.show()); S.main.on('closed', () => (S.main = null));
}
function openWizard() {
  if (S.wizard && !S.wizard.isDestroyed()) { S.wizard.show(); S.wizard.focus(); return; }
  S.wizard = lock(new BrowserWindow(base({ width: 600, height: 430, title: 'Assistant Toby Bridge' }))); S.wizard.loadFile(path.join(UI, 'wizard.html'));
  S.wizard.once('ready-to-show', () => { S.wizard.show(); S.wizard.focus(); }); S.wizard.on('closed', () => (S.wizard = null));
}
const museText = () => `Crée un connecteur personnalisé nommé « Toby Bridge » pour agir sur mon ordinateur.
- Serveur MCP : ${settings.relayUrl}/mcp
- Transport : Streamable HTTP
- Authentification : en-tête Authorization: Bearer <jeton>. Demande-moi le jeton dans ta fenêtre sécurisée, jamais dans la discussion.
Enregistre ce connecteur pour toutes nos discussions, puis appelle l'outil health et dis-moi si mon ordinateur répond.
Ensuite, pour mes apps, utilise de préférence l'outil do : toutes les étapes en un seul appel.`;
function openMenu() {
  if (S.menu && !S.menu.isDestroyed()) return S.menu.close();
  const W = 232, H = settings.web ? 236 : 202, p = screen.getCursorScreenPoint(), a = screen.getDisplayNearestPoint(p).workArea;
  S.menu = lock(new BrowserWindow(base({ width: W, height: H, x: Math.round(Math.min(p.x, a.x + a.width - W)), y: Math.round(p.y < a.y + a.height / 2 ? Math.max(a.y, p.y) : Math.min(Math.max(a.y, p.y - H), a.y + a.height - H)), skipTaskbar: true, alwaysOnTop: true })));
  S.menu.loadFile(path.join(UI, 'menu.html')); S.menu.once('ready-to-show', () => { S.menu.show(); S.menu.focus(); });
  S.menu.on('blur', () => S.menu && !S.menu.isDestroyed() && S.menu.close()); S.menu.on('closed', () => (S.menu = null));
}
// Boîte de confirmation : le refus est le choix par défaut, et l'absence de réponse vaut refus
const asks = new Map(); let askChain = Promise.resolve();
function confirm(info) {
  const one = () => new Promise((resolve) => {
    const w = lock(new BrowserWindow(base({ width: 440, height: 262, title: 'Toby Bridge', alwaysOnTop: true, center: true })));
    const id = w.webContents.id; let done = false;
    const end = (v) => { if (done) return; done = true; clearTimeout(t); asks.delete(id); if (!w.isDestroyed()) w.destroy(); resolve(v); };
    const t = setTimeout(() => end(false), 60000);
    asks.set(id, { info, end }); w.on('closed', () => end(false)); w.loadFile(path.join(UI, 'confirm.html'));
    w.once('ready-to-show', () => { w.setAlwaysOnTop(true, 'pop-up-menu'); w.showInactive(); w.flashFrame(true); });   // visible, sans avaler ce que tu es en train de taper
  });
  const r = askChain.then(() => (agent.paused ? false : one())); askChain = r.catch(() => {}); return r;
}

// ---------- curseur de Toby : une fenêtre par écran, affichée seulement pendant l'action ----------
let hideT, over = [];
function overlay(d) {
  let o = S.overlays.get(d.id);
  if (!o || o.w.isDestroyed()) {
    const w = lock(new BrowserWindow({ ...d.bounds, transparent: true, frame: false, resizable: false, movable: false, focusable: false, skipTaskbar: true, show: false, hasShadow: false, roundedCorners: false, webPreferences: { preload: PRE, contextIsolation: true, sandbox: true, backgroundThrottling: false } }));
    w.setIgnoreMouseEvents(true); w.setAlwaysOnTop(true, 'screen-saver'); w.loadFile(path.join(UI, 'overlay.html'));
    o = { w, ready: new Promise((r) => w.webContents.once('did-finish-load', r)) }; S.overlays.set(d.id, o);
  }
  return o;
}
async function cursor(x, y, label) {
  if (!settings.overlay || !Number.isFinite(x)) return;
  const p = process.platform === 'win32' ? screen.screenToDipPoint({ x, y }) : { x, y }, d = screen.getDisplayNearestPoint(p), o = overlay(d);
  await o.ready; if (o.w.isDestroyed()) return;
  for (const [id, k] of S.overlays) if (id !== d.id && !k.w.isDestroyed()) k.w.hide();
  if (!o.w.isVisible()) o.w.showInactive();
  o.w.webContents.send('cursor', { x: p.x - d.bounds.x, y: p.y - d.bounds.y, label });
  clearTimeout(hideT); hideT = setTimeout(() => { for (const k of S.overlays.values()) if (!k.w.isDestroyed()) k.w.hide(); }, 2600);
}
function resetOverlays() { for (const o of S.overlays.values()) if (!o.w.isDestroyed()) o.w.destroy(); S.overlays.clear(); }

// Navigateur intégré : facultatif, chargé seulement si la case est cochée
function web() {
  if (!settings.web) return null;
  return (browser ||= new (require('./agent/browser').TobyBrowser)({ uiDir: UI, preload: PRE, icon: path.join(UI, 'img/icon-256.png'), onEvent: (_k, f, st) => log({ at: Date.now(), tool: 'web', text: 'Téléchargement ' + path.basename(f), state: st === 'completed' ? 'ok' : 'err' }) }));
}

// ---------- agent ----------
function connect() {
  S.relay?.stop(); S.server?.close(); S.relayState = 'offline'; S.relayInfo = '';
  const t = token(); if (!settings.relayUrl) S.relayInfo = 'Relais à créer : lance l’assistant.';
  const r = (S.relay = new Relay({ url: settings.relayUrl, token: t, agent, version: VERSION, fetchFn: (u, o) => net.fetch(u, { ...o, cache: 'no-store' }) }));
  r.on('contact', () => { if (!settings.muse) { settings.muse = Date.now(); save(); refresh(); } });
  r.on('state', (s, i) => { if (S.relay !== r) return; S.relayState = s; S.relayInfo = i || ''; refresh(); }); if (settings.relayUrl) r.start();
  S.server = startServer({ token: t, agent, version: VERSION, onError: (e) => console.error('Serveur local :', e.message) });
  refresh();
}
function pause(on) { agent.pause(on); if (on) for (const a of [...asks.values()]) a.end(false); refresh(); }
function quit() { S.quitting = true; app.quit(); }

ipcMain.handle('state', pub);
ipcMain.handle('log:list', () => S.log.slice(-200));
ipcMain.handle('log:clear', () => { S.log = []; });
ipcMain.handle('log:open', () => { if (!fs.existsSync(AUDIT)) fs.writeFileSync(AUDIT, ''); return osShell.openPath(AUDIT).then((e) => e && osShell.showItemInFolder(AUDIT)); });
ipcMain.handle('save', (_e, n) => {
  const old = settings.relayUrl, clean = {};
  for (const k of ['autostart', 'startMinimized', 'askRisky', 'flash', 'overlay', 'web']) if (typeof n[k] === 'boolean') clean[k] = n[k];
  if (n.mode === 'complet' || n.mode === 'liste') clean.mode = n.mode;
  if (typeof n.relayUrl === 'string') clean.relayUrl = n.relayUrl.trim().replace(/\/(mcp)?\/*$/, '');
  Object.assign(settings, clean); save(); autostart(); if (!settings.web && browser) { browser.dispose(); browser = null; } if (settings.relayUrl !== old) connect(); else { S.relay?.announce(); refresh(); } return pub();
});
ipcMain.handle('token:copy', () => { const t = token(); clipboard.writeText(t); setTimeout(() => { if (clipboard.readText() === t) clipboard.clear(); }, 90000); });
ipcMain.handle('token:regen', () => { sessionToken = ''; settings.tokenEncrypted = ''; clipboard.writeText(token()); connect(); });
ipcMain.handle('pause', (_e, on) => { pause(on ?? !agent.paused); return agent.paused; });
ipcMain.handle('browser:show', () => web()?.show());
ipcMain.handle('selftest', () => runSelfTest({ engine, exe: ENGINE, shell: sh, agent, browser: web(), onStep: (s) => cast('selftest', s) }));
ipcMain.handle('wizard', openWizard);
ipcMain.handle('open', (_e, k) => { const u = { key: cloud.KEY_URL, signup: cloud.SIGNUP_URL }[k]; if (u) return osShell.openExternal(u); });
ipcMain.handle('muse:copy', () => clipboard.writeText(museText()));
ipcMain.handle('perm', (_e, k) => { if (!MAC) return; if (k === 'ax') { systemPreferences.isTrustedAccessibilityClient(true); engine.call('ask', { screen: false }); } else { engine.call('ask', { screen: true }); osShell.openExternal('x-apple.systempreferences:com.apple.preference.security?Privacy_ScreenCapture'); } });
ipcMain.handle('relay:create', async (_e, key, account) => {
  try {
    const script = fs.readFileSync(path.join(__dirname, '../relay/src/index.js'), 'utf8');
    const r = await cloud.createRelay({ key, account, script, api: app.isPackaged ? undefined : process.env.TOBY_CF_API, fetchFn: (u, o) => net.fetch(u, o), onStep: (t) => cast('relay-step', t) });
    settings.relayUrl = r.url; save(); connect(); return { ok: true, ...r };
  } catch (e) { return { ok: false, error: e.message, accounts: e.accounts }; }
});
ipcMain.handle('win', (e, c) => { const w = BrowserWindow.fromWebContents(e.sender); if (c === 'close') w.close(); else if (c === 'min') w.minimize(); else if (c === 'max') w.isMaximized() ? w.unmaximize() : w.maximize(); });
ipcMain.handle('confirm:info', (e) => asks.get(e.sender.id)?.info);
ipcMain.handle('confirm:reply', (e, v) => asks.get(e.sender.id)?.end(v === true));
ipcMain.handle('nav', (_e, c, a) => browser?.nav(c, a));
ipcMain.handle('menu', (_e, c) => { S.menu?.close(); ({ open: openMain, browser: () => web()?.show(), pause: () => pause(!agent.paused), copy: () => clipboard.writeText(token()), restart: () => { engine.stop(); setTimeout(() => { engine.ready = null; engine.start(); connect(); }, 300); }, quit })[c]?.(); });

if (!app.requestSingleInstanceLock()) app.quit();
else {
  app.on('second-instance', (_e, argv) => { if (!argv.includes('--hidden')) openMain(); });
  app.whenReady().then(() => {
    // Sans menu Édition, macOS n'offre ni copier ni coller dans nos champs
    Menu.setApplicationMenu(MAC ? Menu.buildFromTemplate([{ role: 'appMenu' }, { role: 'editMenu' }]) : null); if (MAC) app.dock?.hide(); settings = load(); app.setAppUserModelId('com.intelli.toby-bridge');
    engine = new (MAC ? require('./agent/engine-mac').MacEngine : Engine)(ENGINE, { ownPids: [process.pid], launcher: app.isPackaged ? null : process.env.TOBY_LAUNCHER });
    engine.on('ready', (e) => { S.engine = e.uia ? 'prêt' : 'limité'; if (agent.paused) engine.signal('cancel'); refresh(); });
    engine.on('down', (w) => { S.engine = 'arrêté (' + w + ')'; refresh(); });
    sh = new Shell();
    agent = new Agent({ engine, shell: sh, settings: () => settings, hooks: { fetch: (u, o) => net.fetch(u, o), confirm, cursor: (x, y, l) => cursor(x, y, l).catch(() => {}), log, web: (a) => web().run(a) } });
    S.tray = new Tray(icon('tray')); S.tray.on('click', MAC ? openMenu : openMain); S.tray.on('right-click', openMenu);
    S.hotkey = globalShortcut.register(HOTKEY, () => pause(!agent.paused));
    for (const ev of ['display-added', 'display-removed', 'display-metrics-changed']) screen.on(ev, resetOverlays);
    cleanAutostart(); autostart(); engine.start().catch(() => {}); sh.prewarm(); connect();
    setTimeout(() => settings.overlay && overlay(screen.getPrimaryDisplay()), 1500);        // curseur prêt avant la première action
    const first = settings.seen !== VERSION; if (first) { settings.seen = VERSION; save(); }
    if (first || !(process.argv.includes('--hidden') || settings.startMinimized)) openMain();
    if (!settings.relayUrl) openWizard();
  });
  app.on('window-all-closed', () => {});
  app.on('before-quit', () => { S.quitting = true; S.relay?.stop(); S.server?.close(); engine?.stop(); sh?.close(); browser?.dispose(); globalShortcut.unregisterAll(); });
}
