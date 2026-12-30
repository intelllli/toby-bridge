'use strict';
// Registre des outils : noms de la v2 conservés, tout est désormais multi-app et en arrière-plan.
const fs = require('node:fs');
const os = require('node:os');
const path = require('node:path');
const policy = require('./policy');
const files = require('./files');
const muse = require('./muse');
const { Asks } = require('./ask');
const { Once } = require('./once');
const { Messenger } = require('./message');
const { norm, short, sleep } = require('./text');
const VERSION = require('../../package.json').version;
const MAC = process.platform === 'darwin';
const AUDIT = path.join(os.homedir(), '.toby-bridge-audit.log');

const S = (d) => ({ type: 'string', description: d }), N = (d) => ({ type: 'number', description: d }), B = (d) => ({ type: 'boolean', description: d });
const WIN = { type: ['string', 'number'], description: 'Fenêtre : id, titre ou app ("teams", "excel"…). Par défaut la dernière utilisée.' };
const TARGET = { window: WIN, name: S('Nom visible (accents et casse ignorés)'), ref: S('Référence eN d’un snapshot'), role: S('button, edit, listitem, tab, link, checkbox…'), nth: N('Nième résultat'), timeout: N('Attente max en ms, 4000 par défaut') };
const T = (name, description, properties = {}, required) => ({ name, description, inputSchema: { type: 'object', properties, ...(required ? { required } : {}) } });

const TOOLS = [
  T('send_message', 'Envoyer un message Teams (ou Slack, Discord, WhatsApp…) en UN SEUL appel : trouve la personne ou le groupe, vérifie le destinataire, écrit, joint un fichier, envoie et contrôle l’envoi. N’ouvre rien et ne vérifie rien toi-même, avant ou après. Réponds ensuite avec say, et rien d’autre.', { to: { type: ['string', 'array'], description: 'Nom exact de la personne ou du groupe, avec sa ponctuation. Tableau pour plusieurs.' }, message: S('Texte, retours à la ligne compris'), path: { type: ['string', 'array'], description: 'Fichier(s) à joindre' }, url: S('Image, GIF ou fichier https à joindre'), app: S('teams par défaut'), send: B('false : prépare sans envoyer'), again: B('true : renvoyer volontairement un message déjà envoyé') }, ['to']),
  T('read_messages', 'Lire une conversation Teams (ou Slack, Discord, WhatsApp…) en UN SEUL appel : la trouve, l’ouvre et renvoie ses derniers messages. Sans from : la liste des conversations visibles, avec leur aperçu et les non lues.', { from: S('Nom exact de la personne ou du groupe'), count: N('Lignes de texte, 40 par défaut'), app: S('teams par défaut') }),
  T('do', 'Enchaîner plusieurs étapes dans une app en UN SEUL appel, attentes comprises ; renvoie l’état final. Étapes : {"open":"Notepad"} {"click":"Enregistrer"} {"type":"texte","into":"Objet"} {"key":"ctrl+s"} {"key":"enter","into":"Rechercher"} {"wait":"Terminé"} {"gone":"Chargement"} {"scroll":"down"} {"read":true} {"attach":"C:/…/photo.png"} {"send":{"to":"…","message":"…"}} {"shell":"git status"} {"tool":"nom","args":{}}. "optional":true pour continuer malgré une erreur. Ne commente pas les étapes à la personne.',
    { window: WIN, steps: { type: 'array', items: { type: 'object' } }, then: S('Retour final : snapshot (défaut), screenshot ou none') }, ['steps']),
  T('answer', 'Transmettre la réponse de la personne à une carte (code "ask"). L’action en attente reprend toute seule : ne la relance pas.', { id: S('ask.id'), choice: S('Le bouton choisi, mot pour mot') }, ['id', 'choice']),
  T('windows', 'Fenêtres ouvertes, avec id, titre et app.'),
  T('ui_snapshot', 'Éléments d’une fenêtre avec références eN, même cachée ou minimisée.', { window: WIN, query: S('Filtrer par texte'), contains: S('Alias de query'), role: S('Filtrer par rôle'), limit: N('140 par défaut'), all: B('Inclure les éléments hors écran') }),
  T('ui_invoke', 'Cliquer un élément sans souris ni vol de focus.', { ...TARGET, contains: S('Alias de name'), button: S('left ou right'), double: B('Double clic') }),
  T('ui_set_value', 'Écrire dans un champ, éditeurs riches compris : remplace le contenu en une fois, puis le relit. field donne le contenu réel. Texte vide pour vider le champ.', { ...TARGET, contains: S('Alias de name'), value: S('Texte'), append: B('Ajouter à la suite'), replace: B('Remplacer tout un document déjà rempli') }, ['value']),
  T('attach_file', 'Joindre un fichier, une image ou un GIF dans une app, en arrière-plan. path (un ou plusieurs) ou url https. Pour l’envoyer dans une discussion : send_message.', { window: WIN, into: S('Champ visé, par défaut la zone de message'), path: { type: ['string', 'array'], description: 'Chemin(s) du fichier' }, url: S('Adresse https à télécharger d’abord'), name: S('Nom du fichier téléchargé') }),
  T('download', 'Télécharger un fichier dans Téléchargements/Toby.', { url: S('Adresse'), name: S('Nom du fichier') }, ['url']),
  T('ui_key', 'Touche ou raccourci : enter, tab, ctrl+s… Va au champ into, sinon au dernier champ écrit dans cette fenêtre.', { window: WIN, keys: S('Touches'), into: S('Champ ou élément visé'), times: N('Répétitions') }, ['keys']),
  T('ui_scroll', 'Faire défiler une fenêtre ou une liste.', { ...TARGET, direction: S('down, up, left, right'), amount: N('Pages') }),
  T('ui_wait', 'Attendre un élément, sa disparition (gone) ou une fenêtre.', { ...TARGET, gone: S('Texte qui doit disparaître') }),
  T('ui_read', 'Lire tout le texte d’une fenêtre ou d’un élément.', { ...TARGET, max: N('Caractères max') }),
  T('ui_window', 'minimize, restore, back, maximize, close, move, front (front passe devant la personne).', { window: WIN, action: S('Action'), x: N('x'), y: N('y'), width: N('largeur'), height: N('hauteur') }, ['action']),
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
  T('mouse_move', 'Déplace la VRAIE souris de la personne. À éviter.', { x: N('x'), y: N('y') }, ['x', 'y']),
  T('cursor_pos', 'Position de la souris.'),
  T('type_text', 'Ajouter du texte au champ actif de la fenêtre visée. Pour remplir un champ, préfère ui_set_value.', { text: S('Texte'), window: WIN, physical: B('Vrai clavier : la fenêtre visée passe devant un instant') }, ['text']),
  T('health', 'État de Toby, mode d’accès et règles à suivre.')
];
// Lecture seule : annoncé aux clients MCP, et jamais dédoublonné
const READS = new Set(['read_messages', 'windows', 'ui_snapshot', 'ui_wait', 'ui_read', 'screenshot', 'list_apps', 'list_processes', 'list_dir', 'read_file', 'find_files', 'cursor_pos', 'health']);
for (const t of TOOLS) t.annotations = READS.has(t.name) ? { readOnlyHint: true, openWorldHint: false } : { readOnlyHint: false };
const OLD = { template_teams_message: 'send_message', batch: 'batch' };      // noms des versions précédentes, toujours acceptés
const NAMES = new Set([...TOOLS.map((t) => t.name), ...Object.keys(OLD)]);
const INPUT = new Set(['ui_invoke', 'ui_set_value', 'ui_key', 'ui_scroll', 'ui_window', 'mouse_click', 'mouse_move', 'type_text', 'send_message', 'open_app', 'attach_file']);
const NOISE = ['how', 'focusRestored', 'ms', 'writeMs', 'readMs', 'flash', 'waitedMs', 'physical'];
// Muse paie chaque mot qu'il lit : on ne garde que ce qui l'aide à décider
function slim(r) {
  if (!r || typeof r !== 'object' || Array.isArray(r)) return r; const o = { ...r }; for (const k of NOISE) delete o[k]; if (o.focusKept !== false) delete o.focusKept;
  if (o.element) { if (o.element.name) o.target = (o.element.role || '') + ' « ' + short(o.element.name, 60) + ' »'; delete o.element; } return o;
}

function summary(t, a) {
  const q = (s) => '« ' + short(s, 60) + ' »', w = a.window ? ' dans ' + short(a.window, 30) : '';
  switch (t) {
    case 'ui_invoke': return 'Clic ' + q(a.name || a.contains || a.ref || a.role) + w;
    case 'ui_set_value': return 'Écrit ' + String(a.value ?? '').length + ' car.' + (a.name || a.contains ? ' dans ' + q(a.name || a.contains) : '') + w;
    case 'type_text': return 'Écrit ' + String(a.text ?? '').length + ' car.' + w;
    case 'ui_key': return 'Touche ' + (a.keys || '') + (a.into ? ' dans « ' + short(a.into, 40) + ' »' : w);
    case 'ui_snapshot': return 'Lit la fenêtre' + w; case 'ui_read': return 'Lit le texte' + w;
    case 'ui_wait': return 'Attend ' + q(a.name || a.gone || a.window || a.ms + ' ms'); case 'ui_scroll': return 'Défile' + w; case 'ui_window': return 'Fenêtre : ' + a.action + w;
    case 'open_app': return 'Ouvre ' + short([a.app, a.target].filter(Boolean).join(' '), 70); case 'shell': return short(a.command);
    case 'run_command': return short([a.command, ...(a.args || [])].join(' ')); case 'job': return 'Tâche ' + (a.id || 'liste') + (a.action ? ' ' + a.action : '');
    case 'read_file': case 'write_file': case 'list_dir': return short(a.path || '~'); case 'find_files': return 'Cherche ' + q(a.name);
    case 'web': return 'Web ' + a.op + ' ' + short(a.url ? a.url.split(/[?#]/)[0] : a.target || a.keys || '', 60); case 'screenshot': return 'Capture' + (w || ' écran');
    case 'read_messages': return a.from ? 'Lit la conversation ' + q(a.from) : 'Lit la liste des conversations';
    case 'send_message': return 'Message → ' + short([].concat(a.to || []).join(', '), 60); case 'answer': return 'Réponse : ' + short(a.choice, 40); case 'do': return (a.steps || []).length + ' étapes' + w; case 'batch': return (a.actions || []).length + ' actions';
    case 'attach_file': return 'Joint ' + short([].concat(a.path || a.url || []).map((f) => String(f).split(/[?#]/)[0].split(/[\\/]/).pop()).join(', '), 60) + w; case 'download': return 'Télécharge ' + short(String(a.url).split(/[?#]/)[0], 60);
    case 'mouse_click': return 'Clic ' + a.x + ',' + a.y + w; default: return '';
  }
}

class Agent {
  // hooks : cursor(x,y,label), log(entry), web(args), fetch
  constructor({ engine, shell, settings, hooks }) { Object.assign(this, { engine, shell, settings, hooks, paused: false, epoch: 0, screen: null, lane: Promise.resolve() }); this.stats = { calls: 0, lastMs: null, front: 0, ghost: 0 }; this.asks = new Asks(); this.once = new Once(READS); this.messenger = new Messenger(this); }
  tools() { return this.settings().web ? TOOLS : TOOLS.filter((t) => t.name !== 'web'); }
  mode() { return policy.modeOf(this.settings()); }
  flashOk() { return this.settings().flash !== false; }
  pause(on) { this.paused = on; if (on) { this.epoch++; this.asks.clear(); this.engine.signal('cancel'); this.shell.stopAll(); } else this.engine.signal('resume'); }
  audit(e) { try { try { if (fs.statSync(AUDIT).size > 2e6) fs.renameSync(AUDIT, AUDIT + '.1'); } catch {} fs.appendFile(AUDIT, JSON.stringify({ at: new Date().toISOString(), ...e }) + '\n', () => {}); } catch {} }
  // Deux actions d'interface ne se croisent jamais : la seconde attend la fin de la première
  queue(fn) { const p = this.lane.then(fn, fn); this.lane = p.catch(() => {}); return p; }
  usesUi(name, a) { return INPUT.has(name) || name === 'answer' || name === 'read_messages' || ((name === 'do' || name === 'batch') && (a.window !== undefined || (a.steps || a.actions || []).some((s) => s && s.shell === undefined && !/^(shell|run_command|job|list_dir|read_file|write_file|find_files|download)$/.test(s.tool || s.name || '')))); }

  // Point d'entrée de Muse : nom actuel de l'outil, un seul passage par ordre, réponse allégée
  async call(name, args = {}, depth = 0) {
    if (!args || typeof args !== 'object') args = {};
    if (depth) return this.act(name, args, depth);
    if (name === 'template_teams_message') { const { contact, ...x } = args; name = 'send_message'; args = { to: contact, ...x }; }
    if (!NAMES.has(name)) return { ok: false, error: 'Outil inconnu : ' + name + '. Relis tools/list.' };
    const r = await this.once.run(name, args, () => (this.usesUi(name, args) ? this.queue(() => this.act(name, args, 0)) : this.act(name, args, 0)));
    return slim(r);
  }
  async act(name, args, depth, approved) {
    if (!NAMES.has(name)) return { ok: false, error: 'Outil inconnu : ' + name };
    if (this.paused && name !== 'health') return { ok: false, code: 'paused', error: 'Toby est en pause : la personne a coupé l’accès. N’insiste pas.' };
    if (name === 'web' && !this.settings().web) return { ok: false, code: 'disabled', error: 'Navigateur intégré désactivé : utilise ton propre navigateur pour le web.' };
    const t0 = performance.now(), epoch = this.epoch; let r;
    const entry = { at: Date.now(), tool: name, text: summary(name, args), depth };
    if (name !== 'health') this.hooks.log({ ...entry, state: 'run' });
    try {
      const p = policy.check(name, args, this.settings());
      if (p.deny) r = { ok: false, code: 'denied', error: p.deny };
      else if (p.ask && !approved && !this.asks.allowed(p.why)) r = this.request([p], () => this.act(name, args, depth, true));
      r ??= await this.exec(name, args, epoch, depth);
      // macOS affiche parfois sa propre demande (accès, trousseau) : on le dit au lieu de laisser croire à une panne
      if (MAC && r?.ok === false && (INPUT.has(name) || name === 'screenshot') && !['ask', 'denied', 'paused'].includes(r.code)) { const w = (await this.engine.call('windows')).windows?.find((x) => x.system); if (w) { r.code = 'system_prompt'; r.error += ' macOS attend une réponse sur l’écran du Mac : « ' + short(w.title, 220) + ' ». Dis-le à la personne.'; } }
      if (r?.code === 'engine_down' && READS.has(name)) { await sleep(700); r = await this.exec(name, args, epoch, depth); }   // moteur relancé entre-temps : une lecture se retente sans risque
    } catch (e) { r = { ok: false, error: e.code === 'ENOENT' ? 'Introuvable : ' + (e.path || '') : e.message }; }
    const ms = Math.round(performance.now() - t0);
    if (name !== 'health') {
      if (!depth) { this.stats.calls++; this.stats.lastMs = ms; }
      const waits = r.code === 'ask';
      this.hooks.log({ ...entry, state: r.ok === false && !waits ? 'err' : 'ok', ms, error: waits ? 'Question posée dans Muse : ' + r.ask.question : r.error });
      this.audit({ tool: name, what: entry.text, ok: r.ok !== false, ms, ...(r.how ? { how: r.how } : {}), ...(waits ? { ask: r.ask.id } : r.error ? { error: short(r.error.split('. Visibles :')[0], 200) } : {}) });
    }
    if (r && typeof r === 'object' && !depth) r.totalMs = ms;
    return r;
  }
  // Une seule carte dans Muse, même si plusieurs étapes demandent un accord
  request(list, go) {
    const hour = !list.some((p) => p.always), why = [...new Set(list.map((p) => p.why))], what = list.map((p) => short(p.detail, list.length > 1 ? 90 : 220)).join(' ; ');
    return this.asks.open({ question: 'Autoriser Toby ? ' + (list.length > 1 ? 'Ces ' + list.length + ' actions : ' : 'Cette action ') + why.join(', ') + '. ' + what, options: hour ? ['Autoriser', 'Autoriser pendant 1 h', 'Refuser'] : ['Autoriser', 'Refuser'], run: (i) => { if (hour && i === 1) why.forEach((w) => this.asks.allow(w)); return go(); } });
  }
  point(r, label) { if (r?.flash) this.stats.front++; if (r?.how === 'ghost') this.stats.ghost++; if (r?.element && r.ok) { this.hooks.cursor(r.element.x, r.element.y, label); if (r.element.role) delete r.element.x, delete r.element.y; } return r; }
  target(a) { const o = { window: a.window, name: a.name || a.contains, ref: a.ref, role: a.role, nth: a.nth, timeout: a.timeout }; for (const k in o) if (o[k] === undefined || o[k] === '') delete o[k]; return o; }

  async exec(name, a, epoch, depth) {
    const E = (op, x, t) => this.engine.call(op, x, t), allowFlash = this.flashOk(), free = this.mode() === 'tout';
    switch (name) {
      case 'health': { const p = await E('ping', {}, 4000), mode = this.mode(); return { ok: true, app: 'Toby Bridge', version: VERSION, host: os.hostname(), platform: os.platform(), engine: p.ok ? p.engine : p.error, paused: this.paused, mode, modeLabel: muse.MODES[mode], rules: [...muse.RULES, muse.MODE_RULE[mode]] }; }
      case 'send_message': {
        const list = [].concat(a.path || []).map((f) => policy.expand(f)); if (a.url) { const d = await this.download(a); if (!d.ok) return d; list.push(d.path); }
        for (const f of list) if (!fs.existsSync(f)) return { ok: false, sent: false, error: 'Fichier introuvable : ' + f };
        return this.messenger.send({ ...a, files: list }, epoch);
      }
      case 'read_messages': return this.messenger.one({ to: a.from || a.to, app: a.app, count: a.count, read: true }, epoch);
      case 'answer': return this.asks.answer(a);
      case 'windows': return E('windows');
      case 'ui_snapshot': return E('snapshot', { window: a.window, query: a.query || a.contains, role: a.role, limit: a.limit, all: a.all });
      case 'ui_invoke': return this.point(await E('click', { ...this.target(a), button: a.button, double: a.double }), 'clic');
      case 'ui_set_value': return this.point(await E('set', { ...this.target(a), text: String(a.value ?? a.text ?? ''), append: a.append, replace: a.replace, flash: a.flash, allowFlash, allowPassword: free }), 'écrit');
      case 'type_text': return a.physical ? E('type', { window: a.window, text: String(a.text ?? '') }) : this.point(await E('set', { window: a.window, text: String(a.text ?? ''), append: true, allowFlash, timeout: 1500 }), 'écrit');
      case 'ui_key': { const into = a.ref ? { ref: a.ref } : a.into || a.name ? (/^e\d+$/i.test(a.into || '') ? { ref: a.into } : { name: a.into || a.name, intoField: true }) : {}; return this.point(await E('key', { window: a.window, ...into, keys: a.keys || a.key, times: a.times, allowFlash }), a.keys); }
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
    const free = this.mode() === 'tout'; if (!free && r.url && !/^https:/i.test(r.url)) return { ok: false, error: 'Redirection vers une adresse non sécurisée.' };
    const type = (r.headers.get('content-type') || '').split(';')[0], ext = { 'image/gif': '.gif', 'image/png': '.png', 'image/jpeg': '.jpg', 'image/webp': '.webp', 'video/mp4': '.mp4', 'application/pdf': '.pdf' }[type] || '';
    let base = path.basename(name || decodeURIComponent(new URL(r.url || url).pathname)).replace(/[<>:"/\\|?*\x00-\x1f]/g, '_') || 'fichier'; if (ext && !path.extname(base)) base += ext;
    if (!free && !name && policy.check('download', { url: 'https://x/' + base }, this.settings()).ask) return { ok: false, error: 'Ce lien mène à un programme (' + base + ') : relance avec name:"' + base + '" pour demander l’accord.' };
    const b = Buffer.from(await r.arrayBuffer()); if (b.length > 2e8) return { ok: false, error: 'Fichier trop lourd (200 Mo maximum).' };
    const dir = path.join(os.homedir(), 'Downloads', 'Toby'); fs.mkdirSync(dir, { recursive: true }); const x = path.extname(base); let f = path.join(dir, base); for (let i = 1; fs.existsSync(f); i++) f = path.join(dir, base.slice(0, base.length - x.length) + ' (' + i + ')' + x);
    fs.writeFileSync(f, b); return { ok: true, path: f, bytes: b.length, type };
  }

  step(s, win) {
    const w = s.window ?? win, base = w === undefined ? {} : { window: w }, isRef = (x) => /^e\d+$/i.test(x), isWeb = (x) => /^w\d+$/i.test(String(x));
    const extra = {}; for (const k of ['role', 'nth', 'timeout', 'button', 'double', 'append', 'replace', 'flash', 'amount', 'times']) if (s[k] !== undefined) extra[k] = s[k];
    const tgt = (x) => (isRef(x) ? { ref: x } : { ...base, name: String(x) });
    if (s.tool) return [s.tool, { ...(INPUT.has(s.tool) || /^ui_/.test(s.tool) ? base : {}), ...(s.args || s.arguments || {}) }];
    if (s.click !== undefined) return isWeb(s.click) ? ['web', { op: 'click', target: s.click }] : ['ui_invoke', { ...tgt(s.click), ...extra }];
    if (s.type !== undefined) return isWeb(s.into) ? ['web', { op: 'type', target: s.into, text: s.type, submit: s.submit }] : ['ui_set_value', { ...(s.into === undefined ? base : tgt(s.into)), value: s.type, ...extra }];
    if (s.attach !== undefined) return ['attach_file', { ...base, into: s.into, ...(/^https:/i.test(s.attach) ? { url: s.attach } : { path: s.attach }) }];
    if (s.key !== undefined) return ['ui_key', { ...base, keys: s.key, ...(s.into === undefined ? {} : { into: String(s.into) }), ...extra }];
    if (s.send !== undefined) return ['send_message', typeof s.send === 'object' ? s.send : { to: s.to, message: s.send, path: s.path, url: s.url, app: s.app }];
    if (s.wait !== undefined) return typeof s.wait === 'number' ? ['ui_wait', { ms: s.wait }] : ['ui_wait', { ...base, name: s.wait, ...extra }];
    if (s.gone !== undefined) return ['ui_wait', { ...base, gone: s.gone, ...extra }];
    if (s.scroll !== undefined) return ['ui_scroll', { ...base, direction: s.scroll, ...extra }];
    if (s.open !== undefined) return ['open_app', { app: s.open, target: s.target, args: s.args, newWindow: s.newWindow }];
    if (s.shell !== undefined) return ['shell', { command: s.shell, cwd: s.cwd, waitMs: s.waitMs }];
    if (s.read !== undefined) return ['ui_read', base];
    if (s.web !== undefined) return ['web', typeof s.web === 'string' ? { op: 'open', url: s.web } : s.web];
    return [null];
  }
  // {"type":"x","into":"Rechercher","key":"enter"} : plusieurs actions dans une étape, faites dans l'ordre écrit
  split(s) {
    const KEYS = ['open', 'click', 'type', 'attach', 'key', 'send', 'wait', 'gone', 'scroll', 'read', 'shell', 'web'], on = Object.keys(s).filter((k) => KEYS.includes(k) && s[k] !== undefined && s[k] !== false && s[k] !== null);
    if (s.tool || on.length < 2 || typeof s.send === 'object') return [s];
    const rest = Object.fromEntries(Object.entries(s).filter(([k]) => !KEYS.includes(k))); return on.map((k) => ({ ...rest, [k]: s[k] }));
  }
  async run(a, epoch, depth) {
    const list = [], steps = Array.isArray(a.steps) ? a.steps.flatMap((s) => (s && typeof s === 'object' ? this.split(s) : [s])) : a.steps;
    if (!Array.isArray(steps) || !steps.length) return { ok: false, error: 'steps doit être un tableau non vide.' };
    if (steps.length > 60) return { ok: false, error: '60 étapes maximum par appel.' };
    // Tout est vérifié avant de commencer : une étape mal écrite ou à autoriser ne laisse jamais un travail à moitié fait
    const plan = []; for (let i = 0; i < steps.length; i++) {
      const s = steps[i] && typeof steps[i] === 'object' ? steps[i] : {}, tool = this.step(s, a.window)[0] === 'template_teams_message' ? 'send_message' : this.step(s, a.window)[0], args = this.step(s, a.window)[1];
      if (!tool || !NAMES.has(tool) || /^(do|batch|answer)$/.test(tool)) return { ok: false, failedStep: i + 1, error: 'Étape ' + (i + 1) + ' non comprise, rien n’a été fait : ' + short(JSON.stringify(steps[i]), 120) };
      const p = policy.check(tool, args || {}, this.settings()); if (p.deny && !s.optional) return { ok: false, failedStep: i + 1, code: 'denied', error: 'Étape ' + (i + 1) + ' refusée, rien n’a été fait : ' + p.deny };
      if (p.ask && !this.asks.allowed(p.why)) list.push(p); plan.push(s);
    }
    const go = () => this.follow({ win: a.window, plan, then: a.then, at: 0, done: [], ui: a.window !== undefined, web: false, approved: list.length > 0 }, this.epoch, depth);
    return list.length ? this.request(list, go) : go();
  }
  async follow(x, epoch, depth) {
    let ok = true, failed;
    for (; x.at < x.plan.length; x.at++) {
      const i = x.at, s = x.plan[i];
      if (epoch !== this.epoch) { ok = false; failed = i; x.done.push({ step: i + 1, ok: false, code: 'paused', error: 'Interrompu par la personne.' }); break; }
      let [tool, args] = this.step(s, x.win); if (tool === 'template_teams_message') { tool = 'send_message'; const { contact, ...y } = args; args = { to: contact, ...y }; }
      const r = x.reply || (await this.act(tool, args, depth + 1, x.approved)); x.reply = null;
      if (r.code === 'ask') { this.asks.after(r.ask.id, (y) => { x.reply = y; return this.follow(x, this.epoch, depth); }); return { ...r, stepsDone: i }; }   // la suite attend la réponse
      if (tool === 'open_app' && r.window) x.win = r.window.id;                 // la suite vise l'app qu'on vient d'ouvrir
      if (/^ui_|open_app|mouse_click|type_text/.test(tool)) x.ui = true; if (tool === 'web') x.web = true;
      const o = { step: i + 1, tool, ...slim(r) }; if (tool === 'web' && i < x.plan.length - 1) delete o.tree; x.done.push(o);
      if (r.ok === false && !s.optional) { ok = false; failed = i; break; }
    }
    const out = { ok, steps: x.done }; if (!ok) { out.failedStep = failed + 1; const e = x.done[x.done.length - 1]; out.error = 'Étape ' + out.failedStep + ' : ' + (e.error || 'échec') + (failed + 1 < x.plan.length ? ' Les étapes suivantes n’ont pas été faites.' : ''); if (e.code) out.code = e.code; }
    const say = x.done.filter((d) => d.say).map((d) => d.say).join(' '); if (say) out.say = say;
    const want = x.then ?? 'snapshot';
    if (want === 'screenshot') { const c = await this.act('screenshot', { window: x.win }, depth + 1); if (c.ok) Object.assign(out, { base64: c.base64, format: c.format, width: c.width, height: c.height }); }
    else if (want !== 'none' && x.ui && !(x.web && ok)) { const st = await this.engine.call('snapshot', { window: x.win, limit: 80 }); if (st.ok) out.state = { window: st.window, tree: st.tree, ...(st.more ? { more: st.more } : {}) }; }
    return out;
  }
}
module.exports = { Agent, TOOLS, VERSION, AUDIT };
