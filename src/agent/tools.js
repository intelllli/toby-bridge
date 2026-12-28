'use strict';
// Registre des outils : noms de la v2 conservés, tout est désormais multi-app et en arrière-plan.
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const policy = require('./policy');
const files = require('./files');
const VERSION = require('../../package.json').version;
const MAC = process.platform === 'darwin';
const AUDIT = path.join(os.homedir(), '.toby-bridge-audit.log');

const S = (d) => ({ type: 'string', description: d }), N = (d) => ({ type: 'number', description: d }), B = (d) => ({ type: 'boolean', description: d });
const WIN = { type: ['string', 'number'], description: 'Fenêtre : id, titre ou app ("teams", "excel"…). Par défaut la dernière utilisée.' };
const TARGET = { window: WIN, name: S('Nom visible (accents et casse ignorés)'), ref: S('Référence eN d’un snapshot'), role: S('button, edit, listitem, tab, link, checkbox…'), nth: N('Nième résultat'), timeout: N('Attente max en ms, 4000 par défaut') };
const T = (name, description, properties = {}, required) => ({ name, description, inputSchema: { type: 'object', properties, ...(required ? { required } : {}) } });

const TOOLS = [
  T('do', 'LE plus rapide : enchaîne plusieurs étapes en un seul appel, attentes comprises, et renvoie l’état final. Étapes : {"open":"Notepad"} {"click":"Envoyer"} {"type":"texte","into":"Objet"} {"key":"ctrl+s"} {"wait":"Terminé"} {"gone":"Chargement"} {"scroll":"down"} {"read":true} {"attach":"C:/…/photo.png"} {"shell":"git status"} {"tool":"nom","args":{}}. "optional":true pour continuer malgré une erreur.',
    { window: WIN, steps: { type: 'array', items: { type: 'object' } }, then: S('Retour final : snapshot (défaut), screenshot ou none') }, ['steps']),
  T('windows', 'Fenêtres ouvertes, avec id, titre et app.'),
  T('ui_snapshot', 'Éléments d’une fenêtre avec références eN, même cachée ou minimisée.', { window: WIN, query: S('Filtrer par texte'), contains: S('Alias de query'), role: S('Filtrer par rôle'), limit: N('140 par défaut'), all: B('Inclure les éléments hors écran') }),
  T('ui_invoke', 'Cliquer un élément sans souris ni vol de focus.', { ...TARGET, contains: S('Alias de name'), button: S('left ou right'), double: B('Double clic') }),
  T('ui_set_value', 'Écrire dans un champ, vérifié par relecture. flash:true pour les éditeurs riches (Teams, Notion) : bascule éclair d’environ 0,1 s pendant une pause de l’utilisateur.', { ...TARGET, contains: S('Alias de name'), value: S('Texte'), append: B('Ajouter à la suite'), flash: B('Forcer la bascule éclair') }, ['value']),
  T('attach_file', 'Joindre un fichier, une image ou un GIF dans une conversation ou un mail, en arrière-plan. path (un ou plusieurs) ou url https. Le presse-papiers de l’utilisateur est remis en place. Vérifie puis envoie ensuite avec ui_invoke.', { window: WIN, into: S('Champ visé, par défaut la zone de message'), path: { type: ['string', 'array'], description: 'Chemin(s) du fichier' }, url: S('Adresse https à télécharger d’abord'), name: S('Nom du fichier téléchargé') }),
  T('download', 'Télécharger un fichier https dans Téléchargements/Toby.', { url: S('Adresse'), name: S('Nom du fichier') }, ['url']),
  T('ui_key', 'Touche ou raccourci vers une fenêtre : enter, tab, ctrl+s…', { window: WIN, keys: S('Touches'), times: N('Répétitions') }, ['keys']),
  T('ui_scroll', 'Défiler.', { ...TARGET, direction: S('down, up, left, right'), amount: N('Pages') }),
  T('ui_wait', 'Attendre un élément, sa disparition (gone) ou une fenêtre.', { ...TARGET, gone: S('Texte qui doit disparaître') }),
  T('ui_read', 'Lire tout le texte d’une fenêtre ou d’un élément.', { ...TARGET, max: N('Caractères max') }),
  T('ui_window', 'minimize, restore, back, maximize, close, move, front (front passe devant l’utilisateur).', { window: WIN, action: S('Action'), x: N('x'), y: N('y'), width: N('largeur'), height: N('hauteur') }, ['action']),
  T('screenshot', 'Capture JPEG. Avec window : capture cette fenêtre même cachée derrière les autres. En dernier recours.', { window: WIN, monitor: N('Écran 1, 2…'), maxWidth: N('1280 par défaut'), quality: N('70 par défaut') }),
  T('open_app', 'Ouvrir n’importe quelle app installée, un fichier ou un dossier, en arrière-plan.', { app: S('Nom, chemin ou exécutable'), target: S('Fichier, dossier ou URL à ouvrir avec'), args: S('Arguments'), newWindow: B('Forcer une nouvelle fenêtre'), front: B('Passer devant') }, ['app']),
  T('list_apps', 'Apps installées.', { query: S('Filtre') }),
  T('shell', '' + (MAC ? 'Commande zsh en arrière-plan.' : 'Commande PowerShell ou cmd en arrière-plan.') + ' Au-delà de waitMs, elle continue comme tâche (jobId).', { command: S('Commande'), shell: S('powershell (défaut) ou cmd'), cwd: S('Dossier'), background: B('Lancer sans attendre'), waitMs: N('20000 par défaut') }, ['command']),
  T('run_command', 'Lancer un programme avec ses arguments, sans interpréteur.', { command: S('Programme'), args: { type: 'array', items: { type: 'string' } }, cwd: S('Dossier'), background: B('Sans attendre'), waitMs: N('Attente max') }, ['command']),
  T('job', 'Suivre une tâche de fond (nouvelle sortie seulement), ou action:"stop". Sans id : liste.', { id: S('jobId'), action: S('stop'), waitMs: N('Attendre de la nouvelle sortie') }),
  T('list_processes', 'Processus en cours.'),
  T('list_dir', 'Contenu d’un dossier (~ et %VAR% acceptés).', { path: S('Dossier') }),
  T('read_file', 'Lire un fichier texte.', { path: S('Fichier'), offset: N('Octet de départ'), max: N('Octets max') }, ['path']),
  T('write_file', 'Écrire un fichier texte. L’ancienne version est gardée en .toby-bak.', { path: S('Fichier'), text: S('Contenu'), append: B('Ajouter à la fin') }, ['path', 'text']),
  T('find_files', 'Chercher des fichiers par nom ou motif *.pdf.', { path: S('Dossier, ~ par défaut'), name: S('Nom ou motif') }, ['name']),
  T('web', 'Navigateur caché de Toby. op : open(url), snapshot, click(target), type(target,text,submit), key(keys), select(target,text), scroll(direction), read, back, screenshot, show, hide. target : référence wN ou texte visible. Chaque action renvoie la page à jour.', { op: S('Opération'), url: S('Adresse'), target: S('wN ou texte'), text: S('Texte'), submit: B('Valider avec Entrée'), keys: S('Touches'), direction: S('down ou up'), limit: N('Éléments max') }, ['op']),
  T('mouse_click', 'Cliquer aux coordonnées du dernier screenshot. En arrière-plan par défaut ; physical:true utilise la vraie souris.', { x: N('x'), y: N('y'), window: WIN, button: S('left ou right'), double: B('Double clic'), physical: B('Vraie souris') }),
  T('mouse_move', 'Déplace la VRAIE souris de l’utilisateur. À éviter.', { x: N('x'), y: N('y') }, ['x', 'y']),
  T('cursor_pos', 'Position de la souris.'),
  T('type_text', 'Écrire dans le champ actif de la fenêtre visée. physical:true pour le vrai clavier.', { text: S('Texte'), window: WIN, physical: B('Vrai clavier') }, ['text']),
  T('batch', 'Ancien format : actions = [{name, arguments}]. Préférer do.', { actions: { type: 'array', items: { type: 'object' } } }, ['actions']),
  T('template_teams_message', 'Message Teams complet en un appel : trouve la conversation, vérifie le destinataire, écrit, joint un fichier si demandé, envoie.', { contact: S('Nom'), message: S('Message'), path: S('Fichier à joindre'), url: S('Image, GIF ou fichier https à joindre') }, ['contact']),
  T('health', 'État de l’agent.')
];
const NAMES = new Set(TOOLS.map((t) => t.name));
const INPUT = new Set(['ui_invoke', 'ui_set_value', 'ui_key', 'ui_scroll', 'ui_window', 'mouse_click', 'mouse_move', 'type_text', 'template_teams_message', 'open_app', 'attach_file']);
const PSEUDO = new Set(['do', 'batch', 'template_teams_message']);

const norm = (s) => String(s ?? '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase().replace(/\s+/g, ' ').trim();
const short = (s, n = 90) => { s = String(s ?? '').replace(/\s+/g, ' '); return s.length > n ? s.slice(0, n) + '…' : s; };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

function summary(t, a) {
  const q = (s) => '« ' + short(s, 60) + ' »', w = a.window ? ' dans ' + short(a.window, 30) : '';
  switch (t) {
    case 'ui_invoke': return 'Clic ' + q(a.name || a.contains || a.ref || a.role) + w;
    case 'ui_set_value': return 'Écrit ' + String(a.value ?? '').length + ' car.' + (a.name || a.contains ? ' dans ' + q(a.name || a.contains) : '') + w;
    case 'type_text': return 'Écrit ' + String(a.text ?? '').length + ' car.' + w;
    case 'ui_key': return 'Touche ' + (a.keys || '') + w;
    case 'ui_snapshot': return 'Lit la fenêtre' + w; case 'ui_read': return 'Lit le texte' + w;
    case 'ui_wait': return 'Attend ' + q(a.name || a.gone || a.window || a.ms + ' ms'); case 'ui_scroll': return 'Défile' + w; case 'ui_window': return 'Fenêtre : ' + a.action + w;
    case 'open_app': return 'Ouvre ' + short([a.app, a.target].filter(Boolean).join(' '), 70); case 'shell': return short(a.command);
    case 'run_command': return short([a.command, ...(a.args || [])].join(' ')); case 'job': return 'Tâche ' + (a.id || 'liste') + (a.action ? ' ' + a.action : '');
    case 'read_file': case 'write_file': case 'list_dir': return short(a.path || '~'); case 'find_files': return 'Cherche ' + q(a.name);
    case 'web': return 'Web ' + a.op + ' ' + short(a.url ? a.url.split(/[?#]/)[0] : a.target || a.keys || '', 60); case 'screenshot': return 'Capture' + (w || ' écran');
    case 'template_teams_message': return 'Teams → ' + short(a.contact, 40); case 'do': return (a.steps || []).length + ' étapes' + w; case 'batch': return (a.actions || []).length + ' actions';
    case 'attach_file': return 'Joint ' + short([].concat(a.path || a.url || []).map((f) => String(f).split(/[?#]/)[0].split(/[\\/]/).pop()).join(', '), 60) + w; case 'download': return 'Télécharge ' + short(String(a.url).split(/[?#]/)[0], 60);
    case 'mouse_click': return 'Clic ' + a.x + ',' + a.y + w; default: return '';
  }
}

class Agent {
  // hooks : confirm(info)→bool, cursor(x,y,label), log(entry), web(args)
  constructor({ engine, shell, settings, hooks }) { Object.assign(this, { engine, shell, settings, hooks, paused: false, epoch: 0, asking: 0, screen: null, listeners: [] }); this.stats = { calls: 0, lastMs: null, front: 0, ghost: 0 }; }
  tools() { return this.settings().web ? TOOLS : TOOLS.filter((t) => t.name !== 'web'); }
  pause(on) { this.paused = on; if (on) { this.epoch++; this.engine.signal('cancel'); this.shell.stopAll(); } else this.engine.signal('resume'); }
  audit(e) { try { try { if (fs.statSync(AUDIT).size > 2e6) fs.renameSync(AUDIT, AUDIT + '.1'); } catch {} fs.appendFile(AUDIT, JSON.stringify({ at: new Date().toISOString(), ...e }) + '\n', () => {}); } catch {} }

  async call(name, args = {}, depth = 0) {
    if (!args || typeof args !== 'object') args = {};
    if (!NAMES.has(name)) return { ok: false, error: 'Outil inconnu : ' + name };
    if (this.paused && name !== 'health') return { ok: false, code: 'paused', error: 'Toby est en pause : l’utilisateur a coupé l’accès.' };
    if (name === 'web' && !this.settings().web) return { ok: false, code: 'disabled', error: 'Navigateur intégré désactivé : utilise ton propre navigateur (extension) pour le web.' };
    const t0 = performance.now(), epoch = this.epoch; let r;
    const entry = { at: Date.now(), tool: name, text: summary(name, args), depth };
    if (name !== 'health') this.hooks.log({ ...entry, state: 'run' });
    try {
      const p = policy.check(name, args, this.settings());
      if (p.deny) r = { ok: false, code: 'denied', error: p.deny };
      else {
        if (p.ask) {
          this.asking++;
          let yes; try { yes = await this.hooks.confirm({ tool: name, why: p.why, detail: p.detail }); } finally { this.asking--; }
          if (!yes) r = { ok: false, code: 'refused', error: 'Refusé par l’utilisateur (' + p.why + '). Ne contourne pas ce refus.' };
        }
        // Tant qu'une confirmation est affichée, aucune frappe ni clic : Toby ne peut pas se répondre à lui-même
        for (let i = 0; !r && this.asking && INPUT.has(name) && i < 900; i++) await sleep(100);
        if (!r && epoch !== this.epoch) r = { ok: false, code: 'paused', error: 'Interrompu par l’utilisateur.' };
        r ??= await this.exec(name, args, epoch, depth);
      }
    } catch (e) { r = { ok: false, error: e.code === 'ENOENT' ? 'Introuvable : ' + (e.path || '') : e.message }; }
    const ms = Math.round(performance.now() - t0);
    if (name !== 'health') {
      if (!depth) { this.stats.calls++; this.stats.lastMs = ms; }
      this.hooks.log({ ...entry, state: r.ok === false ? 'err' : 'ok', ms, error: r.error });
      this.audit({ tool: name, what: entry.text, ok: r.ok !== false, ms, ...(r.error ? { error: short(r.error.split('. Visibles :')[0], 200) } : {}) });
    }
    if (r && typeof r === 'object' && !depth) r.totalMs = ms;
    return r;
  }
  point(r, label) { if (r?.flash) this.stats.front++; if (r?.how === 'ghost') this.stats.ghost++; if (r?.element && r.ok) { this.hooks.cursor(r.element.x, r.element.y, label); if (r.element.role) delete r.element.x, delete r.element.y; } return r; }
  target(a) { const o = { window: a.window, name: a.name || a.contains, ref: a.ref, role: a.role, nth: a.nth, timeout: a.timeout }; for (const k in o) if (o[k] === undefined || o[k] === '') delete o[k]; return o; }

  async exec(name, a, epoch, depth) {
    const E = (op, x, t) => this.engine.call(op, x, t), allowFlash = this.settings().flash !== false;
    switch (name) {
      case 'health': { const p = await E('ping', {}, 4000); return { ok: true, host: os.hostname(), platform: os.platform(), version: VERSION, engine: p.ok ? p.engine : p.error, paused: this.paused, mode: this.settings().mode || 'complet', tools: this.tools().map((t) => t.name) }; }
      case 'windows': return E('windows');
      case 'ui_snapshot': return E('snapshot', { window: a.window, query: a.query || a.contains, role: a.role, limit: a.limit, all: a.all });
      case 'ui_invoke': return this.point(await E('click', { ...this.target(a), button: a.button, double: a.double }), 'clic');
      case 'ui_set_value': return this.point(await E('set', { ...this.target(a), text: String(a.value ?? a.text ?? ''), append: a.append, flash: a.flash, allowFlash }), 'écrit');
      case 'type_text': return a.physical ? E('type', { text: a.text }) : this.point(await E('set', { window: a.window, text: String(a.text ?? ''), append: true, allowFlash, timeout: 1500 }), 'écrit');
      case 'ui_key': return this.point(await E('key', { window: a.window, keys: a.keys || a.key, times: a.times, allowFlash }), a.keys);
      case 'download': return this.download(a);
      case 'attach_file': {
        let list = [].concat(a.path || []).map((f) => policy.expand(f)); if (a.url) { const d = await this.download(a); if (!d.ok) return d; list.push(d.path); } if (!list.length) return { ok: false, error: 'path ou url manquant' };
        return { ...this.point(await E('paste', { window: a.window, name: a.into, files: list, allowFlash }, 60000), 'joint'), files: list };
      }
      case 'ui_scroll': return this.point(await E('scroll', { ...this.target(a), direction: a.direction, amount: a.amount }), 'défile');
      case 'ui_wait': return E('wait', { ...this.target(a), gone: a.gone, ms: a.ms, timeout: a.timeout ?? 10000 }, (a.timeout ?? 10000) + 8000);
      case 'ui_read': return E('read', { ...this.target(a), max: a.max });
      case 'ui_window': return E('window', { ...a });
      case 'screenshot': { const r = await E('capture', { window: a.window, monitor: a.monitor, maxWidth: a.maxWidth, quality: a.quality }); if (r.ok && !a.window) this.screen = { scale: r.scale, ...r.origin }; if (r.ok) r.mimeType = 'image/jpeg'; return r; }
      case 'mouse_click': {
        if (a.window !== undefined && !a.physical) return this.point(await E('clickAt', { window: a.window, x: a.x, y: a.y, button: a.button, double: a.double }), 'clic');
        const s = this.screen || { scale: 1, x: 0, y: 0 }, at = a.x === undefined ? {} : { x: Math.round(a.x / s.scale + s.x), y: Math.round(a.y / s.scale + s.y) };
        if (a.physical || a.x === undefined) return this.point(await E('mouse', { action: 'click', button: a.button, double: a.double, ...at }), 'clic');
        return this.point(await E('clickAt', { screen: true, ...at, button: a.button, double: a.double }), 'clic');
      }
      case 'mouse_move': return E('mouse', { action: 'move', x: a.x, y: a.y });
      case 'cursor_pos': return E('cursor');
      case 'open_app': return this.openApp(a);
      case 'list_apps': return E('apps', { query: a.query }, 20000);
      case 'shell': { if (!a.command) return { ok: false, error: 'command manquant' }; return this.shell.run({ command: String(a.command), shell: a.shell, cwd: policy.expand(a.cwd), background: a.background, waitMs: a.waitMs }); }
      case 'run_command': { const args = a.args ?? []; if (!Array.isArray(args) || args.some((x) => typeof x !== 'string')) return { ok: false, error: 'args doit être un tableau de chaînes.' }; return this.shell.run({ exe: String(a.command || ''), args, cwd: policy.expand(a.cwd), background: a.background, waitMs: a.waitMs }); }
      case 'job': return this.shell.job(a);
      case 'list_processes': if (MAC) return this.shell.run({ exe: '/bin/ps', args: ['-axo', 'pid,pcpu,pmem,comm'], cwd: policy.HOME }); return this.shell.run({ exe: 'tasklist', args: ['/FO', 'CSV', '/NH'], cwd: policy.HOME });
      case 'list_dir': return files.listDir(a); case 'read_file': return files.readFile(a);
      case 'write_file': return files.writeFile(a); case 'find_files': return files.findFiles(a);
      case 'web': return this.hooks.web(a);
      case 'do': return this.run(a, epoch, depth);
      case 'batch': return this.run({ steps: (a.actions || []).map((x) => ({ tool: x.name || x.tool, args: x.arguments || x.args || {}, optional: x.optional })), then: 'none' }, epoch, depth);
      case 'template_teams_message': return this.teams(a, epoch);
    }
  }
  openApp(a) {
    const alias = MAC ? { vscode: 'Visual Studio Code', terminal: 'Terminal', explorer: 'Finder', notepad: 'TextEdit', 'bloc-notes': 'TextEdit', teams: 'Microsoft Teams', outlook: 'Microsoft Outlook', word: 'Microsoft Word', excel: 'Microsoft Excel' } : { vscode: 'Visual Studio Code', terminal: 'powershell.exe', powershell: 'powershell.exe', explorer: 'explorer.exe', notepad: 'notepad.exe', teams: 'Microsoft Teams', outlook: 'Outlook' };
    const app = alias[norm(a.app)] || String(a.app || ''), target = a.target ? String(a.target) : '';
    const args = [a.args, target && (/\s/.test(target) && !target.startsWith('"') ? '"' + target + '"' : target)].filter(Boolean).join(' ');
    return this.engine.call('launch', { app, args, newWindow: a.newWindow, front: a.front, cwd: policy.HOME }, 30000);
  }

  async download({ url, name }) {
    const r = await (this.hooks.fetch || fetch)(url, { redirect: 'follow', signal: AbortSignal.timeout(60000) }); if (!r.ok) return { ok: false, error: 'Téléchargement refusé : HTTP ' + r.status };
    if (r.url && !/^https:/i.test(r.url)) return { ok: false, error: 'Redirection vers une adresse non sécurisée.' };
    const type = (r.headers.get('content-type') || '').split(';')[0], ext = { 'image/gif': '.gif', 'image/png': '.png', 'image/jpeg': '.jpg', 'image/webp': '.webp', 'video/mp4': '.mp4', 'application/pdf': '.pdf' }[type] || '';
    let base = path.basename(name || decodeURIComponent(new URL(r.url || url).pathname)).replace(/[<>:"/\\|?*\x00-\x1f]/g, '_') || 'fichier'; if (ext && !path.extname(base)) base += ext;
    if (!name && policy.check('download', { url: 'https://x/' + base }, this.settings()).ask) return { ok: false, error: 'Ce lien mène à un programme : relance download avec son nom pour demander l’accord.' };
    const b = Buffer.from(await r.arrayBuffer()); if (b.length > 2e8) return { ok: false, error: 'Fichier trop lourd (200 Mo maximum).' };
    const dir = path.join(os.homedir(), 'Downloads', 'Toby'); fs.mkdirSync(dir, { recursive: true }); const x = path.extname(base); let f = path.join(dir, base); for (let i = 1; fs.existsSync(f); i++) f = path.join(dir, base.slice(0, base.length - x.length) + ' (' + i + ')' + x);
    fs.writeFileSync(f, b); return { ok: true, path: f, bytes: b.length, type };
  }

  step(s, win) {
    const w = s.window ?? win, base = w === undefined ? {} : { window: w }, isRef = (x) => /^e\d+$/i.test(x), isWeb = (x) => /^w\d+$/i.test(String(x));
    const extra = {}; for (const k of ['role', 'nth', 'timeout', 'button', 'double', 'append', 'flash', 'amount', 'times']) if (s[k] !== undefined) extra[k] = s[k];
    const tgt = (x) => (isRef(x) ? { ref: x } : { ...base, name: String(x) });
    if (s.tool) return [s.tool, { ...(INPUT.has(s.tool) || /^ui_/.test(s.tool) ? base : {}), ...(s.args || s.arguments || {}) }];
    if (s.click !== undefined) return isWeb(s.click) ? ['web', { op: 'click', target: s.click }] : ['ui_invoke', { ...tgt(s.click), ...extra }];
    if (s.type !== undefined) return isWeb(s.into) ? ['web', { op: 'type', target: s.into, text: s.type, submit: s.submit }] : ['ui_set_value', { ...(s.into === undefined ? base : tgt(s.into)), value: s.type, ...extra }];
    if (s.attach !== undefined) return ['attach_file', { ...base, into: s.into, ...(/^https:/i.test(s.attach) ? { url: s.attach } : { path: s.attach }) }];
    if (s.key !== undefined) return ['ui_key', { ...base, keys: s.key, ...extra }];
    if (s.wait !== undefined) return typeof s.wait === 'number' ? ['ui_wait', { ms: s.wait }] : ['ui_wait', { ...base, name: s.wait, ...extra }];
    if (s.gone !== undefined) return ['ui_wait', { ...base, gone: s.gone, ...extra }];
    if (s.scroll !== undefined) return ['ui_scroll', { ...base, direction: s.scroll, ...extra }];
    if (s.open !== undefined) return ['open_app', { app: s.open, target: s.target, args: s.args, newWindow: s.newWindow }];
    if (s.shell !== undefined) return ['shell', { command: s.shell, cwd: s.cwd, waitMs: s.waitMs }];
    if (s.read !== undefined) return ['ui_read', base];
    if (s.web !== undefined) return ['web', typeof s.web === 'string' ? { op: 'open', url: s.web } : s.web];
    return [null];
  }
  async run({ window: win, steps, then }, epoch, depth) {
    if (!Array.isArray(steps) || !steps.length) return { ok: false, error: 'steps doit être un tableau non vide.' };
    if (steps.length > 60) return { ok: false, error: '60 étapes maximum par appel.' };
    const done = []; let ok = true, failed, usedUi = win !== undefined, usedWeb = false;
    for (let i = 0; i < steps.length; i++) {
      if (epoch !== this.epoch) { ok = false; failed = i; done.push({ ok: false, error: 'Interrompu par l’utilisateur.' }); break; }
      const s = steps[i] || {}, [tool, args] = this.step(s, win);
      if (!tool || (PSEUDO.has(tool) && depth > 1) || tool === 'do' || tool === 'batch') { ok = false; failed = i; done.push({ ok: false, error: 'Étape non comprise : ' + short(JSON.stringify(s), 120) }); break; }
      const r = await this.call(tool, args, depth + 1);
      if (tool === 'open_app' && r.window) win = r.window.id;                 // la suite vise l'app qu'on vient d'ouvrir
      if (/^ui_|open_app|mouse_click|type_text/.test(tool)) usedUi = true; if (tool === 'web') usedWeb = true;
      const o = { step: i + 1, tool, ...r }; if (tool === 'web' && i < steps.length - 1) delete o.tree; delete o.focusKept;
      if (r.focusKept === false) o.focusKept = false;
      done.push(o);
      if (r.ok === false && !s.optional) { ok = false; failed = i; break; }
    }
    const out = { ok, steps: done }; if (!ok) out.failedStep = failed + 1;
    const want = then ?? 'snapshot';
    if (want === 'screenshot') { const c = await this.call('screenshot', { window: win }, depth + 1); if (c.ok) Object.assign(out, { base64: c.base64, format: c.format, width: c.width, height: c.height }); }
    else if (want !== 'none' && usedUi && !(usedWeb && ok)) { const st = await this.engine.call('snapshot', { window: win, limit: 80 }); if (st.ok) out.state = { window: st.window, tree: st.tree, ...(st.more ? { more: st.more } : {}) }; }
    return out;
  }

  async teams({ contact, message, path: file, url }, epoch) {
    const t0 = Date.now(), steps = []; contact = String(contact || '').trim(); message = String(message || '');
    if (!contact || (!message.trim() && !file && !url)) return { ok: false, error: 'Il faut un contact, et un message ou un fichier.' };
    const stop = (error, x = {}) => ({ ok: false, template: 'teams_message', contact, sent: false, error, steps, elapsedMs: Date.now() - t0, ...x });
    const go = async (label, tool, args) => { const r = await this.call(tool, args, 1); steps.push({ step: label, ok: r.ok, how: r.how, ...(r.error ? { error: r.error } : {}) }); return r; };
    const open = await go('ouvrir', 'open_app', { app: 'teams' }); if (!open.ok || !open.window) return stop('Teams ne s’ouvre pas.');
    const window = open.window.id, want = norm(contact).split(' ');
    const matches = (n) => want.every((x) => norm(n).split(/[^a-z0-9]+/).includes(x));
    // Conversation déjà dans la liste ? Sinon recherche.
    const find = async () => { const r = await this.engine.call('snapshot', { window, query: want[0], limit: 60 }); return (r.tree || '').split('\n').map((l) => /^(e\d+) (\w+) "(.*?)"/.exec(l)).filter((m) => m && /listitem|treeitem|row|button|link/.test(m[2]) && matches(m[3])).map((m) => ({ ref: m[1], role: m[2], name: m[3] })); };
    const people = (l) => new Set(l.map((x) => norm(x.name).split(/[,|:]| conversation| chat/)[0].slice(0, 60)));
    let hits = await find();
    if (!hits.length) {
      const r = await go('recherche', 'ui_set_value', { window, name: 'Rechercher', value: contact, flash: true, timeout: 2500 });
      if (!r.ok) return stop('Conversation introuvable et recherche indisponible.');
      for (let i = 0; i < 25 && !hits.length && epoch === this.epoch; i++) { await sleep(160); hits = await find(); }
    }
    if (!hits.length) return stop('Aucune conversation au nom de ' + contact + '.');
    const list = hits.filter((h) => /listitem|treeitem|row/.test(h.role)), pool = list.length ? list : hits;
    if (people(pool).size > 1 && want.length < 2) return stop('Plusieurs correspondances : précise le nom complet.', { choices: [...new Set(pool.map((x) => short(x.name, 60)))].slice(0, 8) });
    const c = await go('conversation', 'ui_invoke', { ref: pool[0].ref }); if (!c.ok) return stop(c.error);
    // Jamais d'envoi sans destinataire confirmé par le titre de la fenêtre
    let title = '', sure = false;
    for (let i = 0; i < 30 && !sure; i++) { const w = await this.engine.call('windows'); title = w.windows?.find((x) => x.id === window)?.title || ''; sure = matches(title); if (!sure) await sleep(130); }
    if (!sure) return stop('Destinataire non confirmé (titre : « ' + short(title, 80) + ' »), rien n’a été envoyé.');
    let f; for (const name of ['Taper un message', 'Saisissez un message', 'Tapez un message', 'Type a message']) { f = await this.engine.call('wait', { window, name, timeout: 900 }); if (f.ok) break; }
    if (!f.ok) return stop('Champ de message introuvable.');
    if (file || url) {
      const p = await go('pièce jointe', 'attach_file', { window, into: 'message', path: file, url }); if (!p.ok) return stop(p.error); if (!p.attached) return stop('Pièce jointe non confirmée : vérifie dans Teams avant d’envoyer.');
      // Teams grise « Envoyer » tant que le fichier monte
      await this.engine.call('wait', { window, gone: 'Chargement', timeout: 20000 });
    }
    if (message.trim()) {
      const v = await go('écriture', 'ui_set_value', { ref: f.ref, value: message, append: !!(file || url) }); if (!v.ok) return stop(v.error);
      // Champ illisible pour Windows ? On cherche le texte n'importe où dans la fenêtre avant d'envoyer
      if (!v.verified) { const q = norm(message).split(' ').slice(0, 4).join(' '); const s = await this.engine.call('snapshot', { window, query: q, limit: 5 }); steps.push({ step: 'relecture', ok: !!s.count }); if (!s.count) return stop('Je ne vois pas le texte dans Teams : il est peut-être dans le champ, vérifie avant d’envoyer.'); }
    }
    if (epoch !== this.epoch) return stop('Interrompu avant l’envoi.');
    let s = await go('envoi', 'ui_invoke', { window, name: 'Envoyer', role: 'button', timeout: 1500 });
    if (!s.ok) s = await go('envoi', 'ui_invoke', { window, name: 'Send', role: 'button', timeout: 800 });
    if (!s.ok) return stop('Message écrit mais bouton Envoyer introuvable : il attend dans Teams.');
    let empty = false; for (let i = 0; i < 12 && !empty; i++) { await sleep(100); const r = await this.engine.call('read', { ref: f.ref }); empty = !r.ok || !message.trim() || !norm(r.text).includes(norm(message).slice(0, 40)); }
    return { ok: true, template: 'teams_message', contact, conversation: title, sent: true, confirmed: empty, steps, elapsedMs: Date.now() - t0 };
  }
}
module.exports = { Agent, TOOLS, VERSION, AUDIT };
