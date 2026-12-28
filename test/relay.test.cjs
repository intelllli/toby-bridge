// Relais réel (wrangler dev) + agent réel, moteur simulé : mesure l'aller-retour.
const { Relay } = require('../src/agent/relay'); const { Agent, VERSION } = require('../src/agent/tools');
const { Shell } = require('../src/agent/shell');
const URL_ = process.env.RELAY || 'http://127.0.0.1:8799', token = 'x'.repeat(20) + 'jeton-de-test-0123456789';
const engine = { call: async (op, a) => (op === 'click' ? { ok: true, how: 'invoke', element: { x: 1, y: 2, role: 'button', name: a.name }, focusKept: true } : { ok: true, op, tree: 'e1 button "A"', window: { id: 1 } }), signal() {} };
const agent = new Agent({ engine, shell: new Shell(), settings: () => ({ mode: 'complet' }), hooks: { confirm: async () => false, cursor() {}, log() {}, web: async (a) => ({ ok: true, a }) } });
const call = async (name, args, tk = token) => { const r = await fetch(URL_ + '/mcp', { method: 'POST', headers: { authorization: 'Bearer ' + tk, 'content-type': 'application/json' }, body: JSON.stringify({ jsonrpc: '2.0', id: 1, method: 'tools/call', params: { name, arguments: args } }) }); return r.json(); };
const med = (a) => a.sort((x, y) => x - y)[a.length >> 1].toFixed(1);
(async () => {
  console.log('hors ligne →', (await call('health', {})).result.content[0].text);
  for (const mode of ['push', 'long-poll']) {
    const r = new Relay({ url: URL_, token, agent, version: VERSION, WS: mode === 'push' ? WebSocket : null }); if (mode !== 'push') r.WS = null;
    await new Promise((ok) => { r.on('state', (s, i) => { console.log(mode, 'état', s, i || ''); if (s !== 'offline') ok(); }); r.start(); if (mode !== 'push') setTimeout(ok, 1500); });
    await new Promise((z) => setTimeout(z, 300));
    const t = []; for (let i = 0; i < 40; i++) { const a = performance.now(); const x = await call('ui_invoke', { name: 'Envoyer' }); if (!x.result?.structuredContent?.ok) throw new Error(JSON.stringify(x)); t.push(performance.now() - a); }
    console.log(mode, 'aller-retour médian', med(t), 'ms');
    const a = performance.now(); const slow = agent.call('ui_wait', {}); await Promise.all(Array.from({ length: 10 }, () => call('ui_invoke', { name: 'x' }))); console.log('10 en parallèle', (performance.now() - a).toFixed(0), 'ms'); await slow;
    r.stop(); await new Promise((z) => setTimeout(z, 700));
  }
  console.log('mauvais jeton →', (await call('health', {}, 'y'.repeat(40))).result.content[0].text.slice(0, 60)); process.exit(0);
})().catch((e) => { console.error(e); process.exit(1); });
