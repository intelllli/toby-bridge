// Relais réel (wrangler dev) + agent réel, moteur simulé : vitesse, coupures, doublons, réponses longues.
const { Relay } = require('../src/agent/relay'); const { Agent, VERSION } = require('../src/agent/tools'); const { Shell } = require('../src/agent/shell');
const URL_ = process.env.RELAY || 'http://127.0.0.1:8799', token = 'x'.repeat(20) + 'jeton-de-test-0123456789' + Date.now(); const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
let slow = 0, runs = 0; const engine = { call: async (op, a) => { if (op === 'click') { runs++; if (slow) await sleep(slow); return { ok: true, how: 'invoke', element: { x: 1, y: 2, role: 'button', name: a.name }, focusKept: true }; } return { ok: true, op, engine: 'x', tree: 'e1 button "A"', window: { id: 1 } }; }, signal() {} };
const agent = new Agent({ engine, shell: new Shell(), settings: () => ({ mode: 'tout' }), hooks: { cursor() {}, log() {}, web: async (a) => ({ ok: true, a }) } });
const rpc = async (method, params, tk = token) => { const r = await fetch(URL_ + '/mcp', { method: 'POST', headers: { authorization: 'Bearer ' + tk, 'content-type': 'application/json', accept: 'application/json, text/event-stream' }, body: JSON.stringify({ jsonrpc: '2.0', id: 1, method, params }) }); const t = await r.text(); return { raw: t, j: t.trim() ? JSON.parse(t) : null, status: r.status }; };
const call = async (name, args, tk) => { const r = await rpc('tools/call', { name, arguments: args }, tk); return r.j.result ? JSON.parse(r.j.result.content[0].text) : r.j; };
const med = (a) => a.sort((x, y) => x - y)[a.length >> 1].toFixed(1); let n = 0, ko = 0; const ok = (nom, c, d = '') => { n++; if (!c) ko++; console.log(c ? 'OK ' : 'KO ', nom, d); };
const link = async (WS) => { const r = new Relay({ url: URL_, token, agent, version: VERSION, WS }); if (!WS) r.WS = null; await new Promise((z) => { r.on('state', (s) => s !== 'offline' && z()); r.start(); if (!WS) setTimeout(z, 1500); }); await sleep(250); return r; };
(async () => {
  ok('ordinateur éteint : réponse claire', (await call('health', {})).code === 'offline');
  let r = await link(WebSocket); const h = await call('health', {}); ok('health', h.ok && h.version === VERSION && h.mode === 'tout' && h.rules.length > 5);
  const init = await rpc('initialize', { protocolVersion: '2025-06-18' }); ok('poignée de main avec les règles', /3 messages maximum/.test(init.j.result.instructions || '') && init.j.result.serverInfo.version === VERSION); ok('liste des outils', (await rpc('tools/list')).j.result.tools.some((t) => t.name === 'send_message')); ok('notification acceptée', (await rpc('notifications/initialized')).status === 202);
  const t = []; for (let i = 0; i < 30; i++) { const a = performance.now(); await call('ui_invoke', { name: 'B' + i }); t.push(performance.now() - a); } ok('30 clics', runs === 30, 'aller-retour médian ' + med(t) + ' ms');
  runs = 0; slow = 700; const two = await Promise.all([call('ui_invoke', { name: 'Envoyer' }), sleep(200).then(() => call('ui_invoke', { name: 'Envoyer' }))]); ok('même ordre reçu deux fois : fait une fois', runs === 1 && two.every((x) => x.ok) && two[1].repeated);
  runs = 0; slow = 1500; const p = call('ui_invoke', { name: 'Coupure' }); await sleep(500); r.ws.close(); const c = await p; ok('coupure pendant l’action : résultat rendu, action faite une fois', c.ok && runs === 1, JSON.stringify(c).slice(0, 90));
  r.stop(); await sleep(300); const w = call('health', {}); await sleep(1200); r = await link(WebSocket); ok('appel pendant une coupure courte : il attend le retour', (await w).ok === true);
  slow = 18000; const long = await rpc('tools/call', { name: 'ui_invoke', arguments: { name: 'Long' } }); ok('action de 18 s : connexion gardée ouverte, JSON valide', long.raw.startsWith(' ') && JSON.parse(long.j.result.content[0].text).ok); slow = 0;
  r.stop(); await sleep(600); r = await link(null); ok('secours sans WebSocket', (await call('health', {})).ok); r.stop();
  ok('mauvais jeton : salon vide', (await call('health', {}, 'y'.repeat(40))).code === 'offline'); ok('jeton absent refusé', (await fetch(URL_ + '/mcp', { method: 'POST' })).status === 401);
  console.log(n - ko + '/' + n); process.exit(ko ? 1 : 0);
})().catch((e) => { console.error(e); process.exit(1); });
