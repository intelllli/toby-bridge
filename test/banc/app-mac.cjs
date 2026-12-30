// Essai de l'app Mac telle qu'elle est livrée : premier lancement, choix de l'accès, jeton, serveur local, actions réelles, cartes, diagnostic.
// Machine d'essai jetable uniquement. node test/banc/app-mac.cjs "dist-mac/…/Toby Bridge.app"
if (!process.env.CI) { console.log('Réservé à la machine d’essai.'); process.exit(1); }
const fs = require('node:fs'), os = require('node:os'), path = require('node:path'); const { execFileSync } = require('node:child_process'); const R = path.join(__dirname, '../..'), APP = path.resolve(process.argv[2]), CAP = process.env.CAPTURES || path.join(R, 'captures');
const { MacEngine } = require(R + '/src/agent/engine-mac'), sleep = (ms) => new Promise((r) => setTimeout(r, ms)); fs.mkdirSync(CAP, { recursive: true });
let ko = 0, n = 0; const ok = (nom, c, d) => { n++; if (!c) ko++; console.log(c ? 'OK ' : 'KO ', nom, d === undefined ? '' : (typeof d === 'string' ? d : JSON.stringify(d)).slice(0, 500)); return c; }, photo = async (x, window) => { const c = await e.call('capture', { window }); if (c.ok) fs.writeFileSync(path.join(CAP, x + '.jpg'), Buffer.from(c.base64, 'base64')); else console.log('    pas de capture', x, c.error); }; let e;
const partie = async (nom, fn) => { console.log('— ' + nom); try { await fn(); } catch (e) { ok(nom + ' : essai interrompu', false, String(e.stack || e).slice(0, 400)); } };
(async () => {
  e = new MacEngine(path.join(R, 'resources/toby-engine-mac'), {}); await e.start(); let jeton = ''; const A = 'Assistant Toby Bridge', M = 'Toby Bridge', clic = (window, name, role) => e.call('click', { window, name, role, timeout: 8000 });
  const rpc = async (method, params) => (await (await fetch('http://127.0.0.1:9477/mcp', { method: 'POST', headers: { authorization: 'Bearer ' + jeton, 'content-type': 'application/json' }, body: JSON.stringify({ jsonrpc: '2.0', id: 1, method, params }) })).json()).result, outil = async (name, args = {}) => JSON.parse((await rpc('tools/call', { name, arguments: args })).content.at(-1).text);
  execFileSync('open', ['-n', APP]);
  await partie('Premier lancement', async () => {
    const w = await e.call('wait', { window: A, name: 'Tout autoriser', timeout: 40000 }); if (!ok('assistant affiché', w.ok, w)) console.log(execFileSync('sh', ['-c', 'pgrep -lf "Toby Bridge" | head; curl -s -o /dev/null -w "serveur local : %{http_code}" http://127.0.0.1:9477/health; ls -t ~/Library/Logs/DiagnosticReports | head -5']).toString(), JSON.stringify(await e.call('windows'))); await photo('1-assistant', A); console.log((await e.call('snapshot', { window: A, all: true })).tree); const r = await clic(A, 'Tout autoriser', 'radio'); ok('Tout autoriser coché', r.ok, r.how || r.error); await sleep(500);
    await clic(A, 'Suivant', 'button'); await sleep(700); await photo('2-autorisations', A); console.log((await e.call('read', { window: A })).text); await e.call('window', { window: A, action: 'close' });
  });
  await partie('Fenêtre principale et jeton', async () => {
    execFileSync('open', [APP]); const w = await e.call('wait', { window: M, name: 'Relais', role: 'tab', timeout: 15000 }); ok('rouvrir l’app montre sa fenêtre', w.ok, w); await photo('3-general', M); await clic(M, 'Relais', 'tab'); await sleep(400); await photo('4-relais', M); const r = await clic(M, 'Copier le jeton', 'button'); await sleep(500); jeton = execFileSync('pbpaste').toString().trim(); ok('jeton copié', r.ok && jeton.length === 72, r.error || jeton.length + ' caractères');
    await clic(M, 'Copier', 'button'); await sleep(400); const t = execFileSync('pbpaste', { env: { ...process.env, LC_CTYPE: 'UTF-8' } }).toString(); ok('consignes pour Muse copiées', /RÈGLES À ENREGISTRER/.test(t) && /Tout autoriser/.test(t), t.length + ' caractères');
  });
  await partie('Serveur local', async () => {
    const h = await outil('health'); ok('health', h.ok && h.version && h.mode === 'tout' && /^\d/.test(h.engine), { v: h.version, mode: h.mode, moteur: h.engine }); const l = await rpc('tools/list'); ok('outils', l.tools.some((t) => t.name === 'send_message') && l.tools.some((t) => t.name === 'answer'), l.tools.length + ' outils');
    const non = await fetch('http://127.0.0.1:9477/health', { headers: { authorization: 'Bearer faux' } }); ok('mauvais jeton refusé', non.status === 401, String(non.status));
    let r = await outil('do', { steps: [{ open: 'Notepad' }, { type: 'Bonjour Toby' }] }); ok('ouvrir TextEdit et écrire, en un appel', r.ok && /Bonjour Toby/.test(r.steps?.[1]?.field || ''), { ms: r.totalMs, err: r.error, steps: r.steps }); await photo('5-textedit', 'TextEdit'); const w = r.state?.window?.id;
    r = await outil('ui_read', { window: w }); ok('relire', /Bonjour Toby/.test(r.text || ''), r.text || r.error);
    r = await outil('shell', { command: 'echo "toby é" && uname -m' }); ok('terminal', r.ok && /toby é/.test(r.stdout), r.stdout || r.error); r = await outil('list_apps', { query: 'text' }); ok('apps installées', r.apps?.includes('TextEdit'), r.apps || r.error);
    r = await outil('screenshot', {}); ok('capture d’écran', r.ok, r.error || r.width + 'x' + r.height);
  });
  await partie('Accès et cartes', async () => {
    const d = fs.mkdtempSync(path.join(os.tmpdir(), 'toby-suppr-')), f = (x) => { const p = path.join(d, x); fs.writeFileSync(p, 'x'); return p; }; let p = f('a'), r = await outil('shell', { command: 'rm "' + p + '"' }); ok('Tout autoriser : aucune question, même pour supprimer', r.ok && !fs.existsSync(p), r);
    await clic(M, 'Accès', 'tab'); await sleep(400); r = await clic(M, 'Demander', 'radio'); await sleep(500); await photo('6-acces', M); const h = await outil('health'); ok('passage à Demander', h.mode === 'demander', h.mode); p = f('b'); r = await outil('shell', { command: 'rm "' + p + '"' }); ok('question renvoyée à Muse, rien de supprimé', r.code === 'ask' && r.ask?.options?.length === 3 && fs.existsSync(p), r);
    const l = (await e.call('windows')).windows.filter((w) => /toby/i.test(w.app)).map((w) => w.title); ok('aucune fenêtre de question sur le Mac', l.every((t) => t === M), l); r = await outil('answer', { id: r.ask?.id, choice: 'Autoriser' }); ok('accord donné dans Muse : fait', r.ok && !fs.existsSync(p), r); p = f('c'); r = await outil('shell', { command: 'rm "' + p + '"' }); r = await outil('answer', { id: r.ask?.id, choice: 'Refuser' }); ok('refus : rien de fait', r.code === 'refused' && fs.existsSync(p), r);
    await clic(M, 'Tout autoriser', 'radio'); await sleep(300);
  });
  await partie('Diagnostic intégré', async () => { await clic(M, 'Diagnostic', 'tab'); await sleep(400); await clic(M, 'Lancer le test', 'button'); let t = ''; for (let i = 0; i < 60 && !/Tout fonctionne ici|à regarder/.test(t); i++) { await sleep(1000); t = (await e.call('read', { window: M })).text || ''; } await photo('7-diagnostic', M); ok('test intégré', /Tout fonctionne ici/.test(t), t); });
  console.log(n - ko + '/' + n); try { execFileSync('pkill', ['-f', APP + '/Contents/MacOS']); execFileSync('pkill', ['-x', 'TextEdit']); } catch {} e.stop(); process.exit(ko ? 1 : 0);
})().catch((x) => { console.error(x); process.exit(1); });
