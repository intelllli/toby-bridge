// Essai complet sur un vrai Windows ou un vrai Mac : vrai moteur, éditeur riche de Teams, fausse app de discussion en arrière-plan.
// node test/banc/essai.cjs [chemin du moteur]
const fs = require('node:fs'), os = require('node:os'), path = require('node:path'); const { spawn, execFileSync } = require('node:child_process');
const MAC = process.platform === 'darwin', R = path.join(__dirname, '../..'), dir = fs.mkdtempSync(path.join(os.tmpdir(), 'toby-banc-')), sleep = (ms) => new Promise((r) => setTimeout(r, ms));
// Le seul fichier utile de l'éditeur, sans ses dépendances
const ED = path.join(__dirname, 'app/ckeditor.js');
if (!fs.existsSync(ED)) { const t = fs.mkdtempSync(path.join(os.tmpdir(), 'toby-ed-')); execFileSync('npm', ['pack', '@ckeditor/ckeditor5-build-inline@41.4.2', '--silent'], { cwd: t, shell: !MAC }); execFileSync('tar', ['-xzf', fs.readdirSync(t)[0], 'package/build/ckeditor.js'], { cwd: t }); fs.copyFileSync(path.join(t, 'package/build/ckeditor.js'), ED); }
process.env.TOBY_TRACE = '1';
const { Agent } = require(R + '/src/agent/tools'), { Shell } = require(R + '/src/agent/shell'), Moteur = MAC ? require(R + '/src/agent/engine-mac').MacEngine : require(R + '/src/agent/engine').Engine;

const lis = () => { try { return JSON.parse(fs.readFileSync(path.join(dir, 'etat.json'), 'utf8')); } catch { return null; } };
const etat = async () => { await sleep(90); for (let i = 0; i < 40; i++) { const s = lis(); if (s) return s; await sleep(30); } return {}; };
const js = async (c) => { const f = path.join(dir, 'ordre.js'); fs.writeFileSync(f + '.t', c + ";''"); fs.renameSync(f + '.t', f); for (let i = 0; i < 80 && fs.existsSync(f); i++) await sleep(25); await sleep(220); };
const brut = (h) => String(h).replace(/<br>/g, '\n').replace(/<\/p><p>/g, '\n').replace(/<[^>]+>/g, '').replace(/&nbsp;/g, ' ').replace(/&amp;/g, '&');
const copie = (t) => (MAC ? execFileSync('pbcopy', { input: t, env: { ...process.env, LC_CTYPE: 'UTF-8' } }) : execFileSync('powershell', ['-NoProfile', '-Command', "Set-Clipboard -Value '" + t + "'"]));
const colle = () => (MAC ? execFileSync('pbpaste') : execFileSync('powershell', ['-NoProfile', '-Command', 'Get-Clipboard -Raw'])).toString().trim();

let ko = 0, n = 0; const traces = [], court = (d) => (d === undefined ? '' : typeof d === 'string' ? d : JSON.stringify(d).slice(0, 600));
const ok = (nom, c, d) => { n++; if (!c) ko++; console.log(c ? 'OK ' : 'KO ', nom, court(d)); if (!c || d?.ms > 2500) for (const t of traces.slice(-30)) console.log('      ', t); traces.length = 0; return c; };
const partie = async (nom, fn) => { console.log('— ' + nom); try { await fn(); } catch (e) { ok(nom + ' : essai interrompu', false, String(e.stack || e).slice(0, 500)); } };

(async () => {
  const e = new Moteur(process.argv[2] || path.join(R, 'resources', MAC ? 'toby-engine-mac' : 'toby-engine.exe'), {}); e.on('trace', (t) => traces.push(t.t + ' ' + t.m)); await e.start();
  const ping = await e.call('ping'); console.log('moteur', JSON.stringify(ping)); if (MAC && !ping.trusted) { console.log('Accessibilité non accordée : essai impossible ici.'); process.exit(2); }
  const app = spawn(require('electron'), [path.join(__dirname, 'app'), '--no-sandbox', '--banc=' + dir], { stdio: 'ignore' }), W = 'Microsoft Teams', APP = 'electron';
  for (let i = 0; i < 160 && lis()?.field !== ''; i++) await sleep(250); await sleep(800); if (MAC) { execFileSync('open', ['-a', 'Finder']); await sleep(900); }
  const front = async () => { const f = await e.call('front'); if (f.ws !== f.pid) console.log('    front : serveur', f.pid, f.app, '| NSWorkspace', f.ws); return f.pid; }, devant = async () => (MAC ? await front() : (await e.call('windows')).windows.find((w) => w.foreground)?.id), avant = await devant(), logs = [];
  const agent = new Agent({ engine: e, shell: new Shell(), settings: () => ({ mode: 'tout' }), hooks: { cursor() {}, log: (x) => logs.push(x), web() {} } }), etapes = () => logs.filter((l) => l.depth === 1 && l.state !== 'run').map((l) => l.text + ' ' + (l.error || 'ok') + ' ' + l.ms + 'ms');
  const f = await e.call('wait', { window: W, name: 'taper un message', timeout: 20000 }); if (!ok('champ trouvé', f.ok, f)) { const s = await e.call('snapshot', { window: W, all: true, limit: 60 }); console.log(s.tree || s.error, '\n', JSON.stringify(await e.call('windows')).slice(0, 1500)); }
  const ref = f.ref, set = (text, o = {}) => e.call('set', { ref, text, allowFlash: false, ...o }), vide = () => js("ed.setData('');K=[];sent=[]"), champ = async () => brut((await etat()).field), dit = async (r) => ({ how: r.how, ms: r.ms, f: (await champ()).slice(0, 160), err: r.error });

  await partie('Écrire en arrière-plan', async () => {
    await vide(); let r = await set('Bonjour, ça va ?'); ok('texte simple', (await champ()) === 'Bonjour, ça va ?' && r.verified, await dit(r)); r = await set('Bonjour, ça va ?'); ok('même texte : pas réécrit', r.how === 'already', r.how || r.error);
    await js("ed.setData('<p>Ancien <strong>brouillon</strong></p><p>deux lignes</p>')"); r = await set('Nouveau texte'); ok('ancien texte remplacé', (await champ()) === 'Nouveau texte', await dit(r));
    r = await e.call('set', { ref, text: ' et la suite', append: true, allowFlash: false }); ok('ajout à la fin', (await champ()) === 'Nouveau texte et la suite', await dit(r));
    const long = Array.from({ length: 12 }, (_, i) => 'Phrase numéro ' + (i + 1) + ' avec du contenu.').join(' '); await vide(); r = await set(long); ok('texte long (' + long.length + ')', (await champ()) === long, await dit(r));
    const l = 'Salut,\n1. pain\n2. lait\nMerci !'; await vide(); r = await set(l); ok('plusieurs lignes : pas envoyé, pas de liste automatique', (await champ()) === l && !(await etat()).sent.length, await dit(r)); r = await set(''); ok('champ vidé', (await etat()).field === '', await dit(r));
    await vide(); await Promise.all([set('Un seul exemplaire'), set('Un seul exemplaire')]); ok('deux ordres identiques : un seul texte', (await champ()) === 'Un seul exemplaire', await champ());
    await vide(); r = await set('Émoji 👍🏽 et « guillemets » — œuf'); ok('émojis et caractères spéciaux', (await champ()) === 'Émoji 👍🏽 et « guillemets » — œuf', await dit(r));
    await vide(); await js('window.__b=setInterval(()=>{const t=performance.now();while(performance.now()-t<300);},480)'); r = await set('Pendant que ça rame'); await js('clearInterval(window.__b)'); await sleep(900); ok('app qui rame : texte exact', (await champ()) === 'Pendant que ça rame', await dit(r));
    copie('ma copie'); await vide(); r = await set('Texte de Toby\nsur deux lignes'); await sleep(400); ok('ton presse-papiers est intact après un collage', colle() === 'ma copie' && (await champ()) === 'Texte de Toby\nsur deux lignes', { presse: colle(), ...(await dit(r)) });
  });
  await partie('Touches', async () => {
    await vide(); await set('Envoyé avec Entrée'); let r = await e.call('key', { window: W, keys: 'enter', allowFlash: false }); await sleep(600); let p = await etat(); ok('Entrée : parti une fois', p.sent.length === 1 && p.field === '', { how: r.how, sent: p.sent.length, K: p.K, err: r.error });
    await vide(); await set('Raccourci'); await e.call('key', { window: W, keys: 'ctrl+a' }); await e.call('key', { window: W, keys: 'backspace' }); await sleep(300); p = await etat(); ok('tout sélectionner puis effacer (bon clavier)', p.field === '', { f: p.field, K: p.K });
  });
  await partie('Envoyer un message', async () => {
    const send = (x) => agent.call('send_message', { app: APP, ...x }); await vide(); logs.length = 0; let r = await send({ to: 'bleu, bleü, bleuet NE PAS ENTRER', message: 'Salut !\nLe code : AB12CD' }); await sleep(400); let p = await etat(); ok('groupe à virgules', r.sent && p.sent.length === 1 && p.sent[0].to.startsWith('bleu') && brut(p.sent[0].html) === 'Salut !\nLe code : AB12CD', { ms: r.totalMs, say: r.say, err: r.error, sent: p.sent, etapes: etapes() });
    r = await send({ to: 'bleu, bleü, bleuet NE PAS ENTRER', message: 'Salut !\nLe code : AB12CD' }); p = await etat(); ok('redemandé : pas renvoyé', p.sent.length === 1 && r.sent, r.say || r.note);
    r = await send({ to: 'Lucien', message: 'Coucou' }); ok('nom ambigu : carte', r.code === 'ask' && (await etat()).sent.length === 1, r.ask || r); r = await agent.call('answer', { id: r.ask?.id, choice: 'Lucien Martin' }); ok('réponse à la carte : bon destinataire', r.sent && (await etat()).sent[1]?.to === 'Lucien Martin', r.say || r.error);
    logs.length = 0; r = await send({ to: 'Groupe caché, été, hiver', message: 'Par la recherche' }); ok('hors liste : par la recherche', r.sent && (await etat()).sent[2]?.to === 'Groupe caché, été, hiver', { say: r.say, err: r.error, etapes: etapes() });
    const img = path.join(dir, 'photo essai.png'); fs.copyFileSync(path.join(R, 'src/ui/img/icon-256.png'), img); logs.length = 0; r = await send({ to: 'Zoé Ferrand', message: 'Voilà la photo', path: img }); p = await etat(); ok('avec un fichier', r.sent && p.sent[3]?.to === 'Zoé Ferrand' && p.sent[3].pj?.[0] === 'photo essai.png', { say: r.say, err: r.error, sent: p.sent[3], etapes: etapes() });
  });
  await partie('Lire', async () => { let r = await agent.call('read_messages', { from: 'Zoé Ferrand', app: APP }); ok('une conversation', r.ok && /Bonjour à tous/.test(r.text) && /Voilà la photo/.test(r.text), r); r = await agent.call('read_messages', { app: APP }); ok('la liste', r.conversations?.some((x) => /bleu, bleü/.test(x)), r); });
  await partie('Fenêtre réduite', async () => {
    await vide(); await e.call('window', { window: W, action: 'minimize' }); await sleep(900); const r = await set('Écrit fenêtre réduite'); ok('écrire dans une fenêtre réduite', (await champ()) === 'Écrit fenêtre réduite', await dit(r)); if (MAC) { await sleep(700); ok('réduite à nouveau', (await e.call('rect', { window: W })).minimized === true, await e.call('rect', { window: W })); } await e.call('window', { window: W, action: 'restore' }); await sleep(900); if (MAC) { execFileSync('open', ['-a', 'Finder']); await sleep(900); }
  });
  ok('ton app est restée devant', (await devant()) === avant, { avant, apres: await devant() });
  await partie('Bascule éclair', async () => {
    await vide(); let r = await set('Passage éclair', { flash: true, allowFlash: true }); await sleep(300); ok('texte exact', (await champ()) === 'Passage éclair', { ...(await dit(r)), flash: r.flash }); ok('ta fenêtre est revenue devant', (await devant()) === avant, { avant, apres: await devant() });
    r = await e.call('type', { window: W, text: ', tapé en vrai' }); await sleep(300); ok('vrai clavier', (await champ()) === 'Passage éclair, tapé en vrai', await dit(r)); ok('ta fenêtre est revenue devant (2)', (await devant()) === avant, { avant, apres: await devant() });
  });
  if (MAC) await partie('Variantes de frappe (mesure)', async () => { for (const via of ['hid', 'hid-lent', 'session', 'annote', 'touches', 'pid']) { await vide(); const r = await e.call('variante', { window: W, via, text: 'essai 12 é' }); await sleep(500); console.log('   ', via, JSON.stringify(await champ()), r.error || ''); } });
  const c = await e.call('capture', { window: W }); ok('capture de la fenêtre cachée', c.ok && c.base64.length > 3000, c.error); if (c.ok && process.env.CAPTURES) { fs.mkdirSync(process.env.CAPTURES, { recursive: true }); fs.writeFileSync(path.join(process.env.CAPTURES, 'fausse-app.jpg'), Buffer.from(c.base64, 'base64')); }
  console.log(n - ko + '/' + n); app.kill(); e.stop(); try { fs.rmSync(dir, { recursive: true, force: true }); } catch {} process.exit(ko ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
