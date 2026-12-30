'use strict';
// Autotest sur le vrai PC : pilote une petite app témoin cachée derrière tes fenêtres et vérifie chaque résultat.
const { spawn } = require('node:child_process');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
async function runSelfTest({ engine, exe, shell, agent, browser, onStep = () => {} }) {
  const out = []; let proc; const W = 'App témoin Toby';
  const step = async (name, fn) => { const t = performance.now(); let ok = false, note = ''; onStep({ name, state: 'run' }); try { const r = await fn(); ok = r === true || r?.ok === true; note = typeof r === 'object' ? r.note || r.error || '' : ''; } catch (e) { note = e.message; } const s = { name, ok, ms: Math.round(performance.now() - t), note, state: ok ? 'ok' : 'err' }; out.push(s); onStep(s); return ok; };
  const has = async (txt) => { for (let i = 0; i < 15; i++) { const r = await engine.call('read', { window: W }); if ((r.text || '').includes(txt)) return true; await sleep(60); } return { ok: false, error: 'Résultat attendu absent : ' + txt }; };
  const fgOf = async () => (await engine.call('windows')).windows?.find((w) => w.foreground)?.id;
  if (process.platform === 'darwin') return mac({ engine, shell, browser, step, out });
  try {
    await step('Moteur natif', async () => { const r = await engine.call('ping'); return { ...r, note: r.engine && 'v' + r.engine }; });
    const [c, a] = engine.argv(['--testapp']); proc = spawn(c, a.length ? a : ['--testapp'], { stdio: 'ignore' }); proc.on('error', () => {});
    await step('Fenêtre ouverte derrière', () => engine.call('wait', { window: W, name: 'Envoyer', timeout: 6000 }));
    const fg = await fgOf();
    await step('Lecture de l’interface', async () => { const r = await engine.call('snapshot', { window: W }); return r.ok && /Envoyer/.test(r.tree) && /Destinataire/.test(r.tree) ? { ok: true, note: r.count + ' éléments' } : { ok: false, error: r.error || 'arbre incomplet' }; });
    await step('Écriture accentuée', () => engine.call('set', { window: W, role: 'edit', name: 'Destinataire', text: 'Éloïse', allowFlash: false }));
    await step('Texte remplacé, jamais doublé', async () => { for (const t of ['Un premier texte', 'Éloïse', 'Éloïse']) { const r = await engine.call('set', { window: W, role: 'edit', name: 'Destinataire', text: t, allowFlash: false }); if (!r.ok || r.field !== t) return { ok: false, error: r.error || 'lu : ' + r.field }; } return true; });
    await step('Clic sans souris', async () => { const r = await engine.call('click', { window: W, name: 'envoyer' }); if (!r.ok) return r; const h = await has('Envoyé 1 à Éloïse'); return h === true ? { ok: true, note: r.how } : h; });
    await step('Boîte de dialogue', async () => { const r = await engine.call('click', { window: W, name: 'Ouvrir une boîte' }); if (!r.ok) return r; const w = await engine.call('wait', { window: W, name: 'Contenu de la boîte', timeout: 3000 }); if (!w.ok) return w; return engine.call('click', { window: W, name: 'OK', role: 'button' }); });
    await step('App minimisée', async () => { await sleep(300); await engine.call('window', { window: W, action: 'minimize' }); await sleep(250); const r = await engine.call('click', { window: W, name: 'envoyer' }); return r.ok ? has('Envoyé 2') : r; });
    await step('Capture fenêtre cachée', async () => { const r = await engine.call('capture', { window: W }); return { ok: r.ok && r.base64.length > 1500, note: r.ok ? Math.round(r.base64.length * 0.75 / 1024) + ' Ko' : r.error }; });
    await step('Ton focus préservé', async () => { await sleep(150); const now = await fgOf(); return now === fg ? true : { ok: false, error: 'la fenêtre active a changé (normal si tu as cliqué pendant le test)' }; });
    await step('Terminal', async () => { const r = await shell.run({ command: 'Write-Output ("to"+"by é")', cwd: require('node:os').homedir() }); return { ok: r.ok && r.stdout.trim() === 'toby é', error: r.stderr || r.error || r.stdout }; });
    if (browser) await step('Navigateur caché', async () => { const r = await browser.run({ op: 'snapshot' }); return r; });
  } finally { try { proc?.kill(); } catch {} engine.call('window', { window: W, action: 'close' }).catch(() => {}); }
  return { ok: out.every((s) => s.ok), steps: out };
}
// Sur Mac : TextEdit, ouvert en arrière-plan sur un fichier temporaire, sert d'app témoin
async function mac({ engine, shell, browser, step: raw, out }) {
  const fs = require('node:fs'), os = require('node:os'), path = require('node:path'), name = 'temoin-toby-' + Date.now() + '.txt', f = path.join(os.tmpdir(), name); fs.writeFileSync(f, 'Bonjour'); let window; const front = () => engine.call('front'), before = await front(); let moved = '';
  const step = async (n, fn) => { const ok = await raw(n, fn); if (before.pid && !moved) { const f = await front(); if (f.pid !== before.pid) moved = n; } return ok; };
  if (!(await step('Moteur natif', async () => { const r = await engine.call('ping'); return { ...r, note: 'v' + r.engine }; }))) return { ok: false, steps: out };
  if (!(await step('Autorisation Accessibilité', async () => { const r = await engine.call('ping'); return r.trusted ? true : { ok: false, error: 'à accorder dans Réglages Système' }; }))) return { ok: false, steps: out };
  await step('App ouverte derrière', async () => { const r = await engine.call('launch', { app: 'TextEdit', file: f }); window = r.window?.id; return r.window ? true : { ok: false, error: r.error || r.note }; });
  await step('Lecture de l’interface', async () => { const r = await engine.call('snapshot', { window }); return { ok: r.ok && r.count > 0, note: r.ok ? r.count + ' éléments' : r.error }; });
  await step('Écriture accentuée', () => engine.call('set', { window, role: 'edit', text: 'Écrit par Toby, à l’arrière-plan' }));
  await step('Relecture', async () => { const r = await engine.call('read', { window, role: 'edit', name: '' }); const t = r.text || (await engine.call('read', { window })).text || ''; return t.includes('Bonjour') && t.split('Écrit par Toby').length === 2 ? true : { ok: false, error: r.error || 'lu : ' + t.slice(0, 80) }; });
  await step('Texte remplacé, jamais doublé', async () => { for (const t of ['Un premier texte', 'Le second']) { const r = await engine.call('set', { window, role: 'edit', text: t, replace: true }); if (!r.ok || r.field !== t) return { ok: false, error: r.error || 'lu : ' + r.field }; } return true; });
  await step('Raccourci au clavier', async () => { const r = await engine.call('key', { window, keys: 'cmd+a' }); if (!r.ok) return r; await sleep(150); const w = await engine.call('set', { window, role: 'edit', text: 'Tapé sans passer devant', keys: true, replace: true, allowFlash: false }); return w.ok && w.field === 'Tapé sans passer devant' ? { ok: true, note: w.how } : { ok: false, error: w.error || 'lu : ' + w.field }; });
  await step('Capture fenêtre cachée', async () => { const r = await engine.call('capture', { window }); return { ok: r.ok, note: r.ok ? Math.round(r.base64.length * 0.75 / 1024) + ' Ko' : r.error }; });
  await step('Ton app reste devant', async () => { const n = await front(); return !before.pid || n.pid === before.pid || /UserNotificationCenter|SecurityAgent|loginwindow/i.test(before.app) ? true : { ok: false, error: 'l’app active est passée de ' + (before.app || '?') + ' à ' + (n.app || '?') + (moved ? ' pendant « ' + moved + ' »' : '') + ' (normal si tu as cliqué)' }; });
  await step('Terminal', async () => { const r = await shell.run({ command: 'echo "toby é"', cwd: os.homedir() }); return { ok: r.ok && r.stdout.trim() === 'toby é', error: r.stderr || r.error }; });
  if (browser) await step('Navigateur caché', () => browser.run({ op: 'snapshot' }));
  await engine.call('key', { window, keys: 'cmd+s' }); await sleep(300); await engine.call('window', { window, action: 'close' }); fs.rm(f, () => {});
  return { ok: out.every((s) => s.ok), steps: out };
}
module.exports = { runSelfTest };
