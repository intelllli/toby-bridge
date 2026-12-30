'use strict';
// Liaison sortante vers le relais. Push WebSocket si le relais v3 est en place ;
// sinon ancien polling, mais adaptatif et sans jamais bloquer pendant une commande.
const { EventEmitter } = require('node:events');
const mcp = require('./mcp');
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

class Relay extends EventEmitter {
  constructor({ url, token, agent, version, fetchFn, WS }) {
    super();
    Object.assign(this, { url: String(url || '').trim().replace(/^ws/, 'http').replace(/\/+$/, ''), token, agent, version, fetch: fetchFn || fetch, WS: WS || globalThis.WebSocket, stopped: false, state: 'offline', hot: 0, seen: new Map() });
  }
  set(state, info) { if (this.state !== state || info) { this.state = state; this.emit('state', state, info); } }
  start() { if (!/^https:\/\//.test(this.url) && !/^http:\/\/(127\.0\.0\.1|localhost)(:|\/|$)/.test(this.url)) { this.set('offline', 'Adresse du relais invalide (https obligatoire).'); return; } this.loop(); }
  stop() { this.stopped = true; try { this.ws?.close(); } catch {} this.wake?.(); }
  async loop() {
    let fails = 0;
    while (!this.stopped) {
      const how = this.WS ? await this.push() : 'unsupported';       // rend la main à la coupure
      if (this.stopped) break;
      if (how === 'dropped') { fails = 0; this.set('offline'); await sleep(250 + Math.random() * 400); continue; }
      if (await this.poll()) fails = 0; else { fails++; this.set('offline', 'Relais injoignable'); await this.nap(Math.min(30000, 1000 * 2 ** Math.min(fails, 5)) * (0.7 + Math.random() * 0.6)); }
    }
  }
  announce() { if (this.state === 'push' && this.ws?.readyState === 1) this.ws.send(this.hello()); }
  hello() { return JSON.stringify({ t: 'hello', v: this.version, tools: this.agent.tools(), instructions: mcp.instructions(this.agent.mode?.()) }); }
  nap(ms) { return new Promise((r) => { const t = setTimeout(r, ms); this.wake = () => { clearTimeout(t); r(); }; }); }
  push() {
    return new Promise((resolve) => {
      let opened = false, alive = Date.now(), beat, ws;
      const end = (v) => { clearInterval(beat); clearTimeout(guard); resolve(v); };
      const guard = setTimeout(() => { if (!opened) { try { ws.close(); } catch {} end('unavailable'); } }, 7000);
      try { ws = this.ws = new this.WS(this.url.replace(/^http/, 'ws') + '/agent', { headers: { 'x-agent-token': this.token } }); } catch { return end('unavailable'); }
      ws.onopen = () => {
        opened = true; clearTimeout(guard); this.set('push');
        ws.send(this.hello());
        beat = setInterval(() => { if (Date.now() - alive > 65000) { try { ws.close(); } catch {} return end('dropped'); } ws.send('ping'); }, 25000);
      };
      ws.onmessage = (e) => { alive = Date.now(); if (e.data === 'pong') return; let m; try { m = JSON.parse(e.data); } catch { return; } this.serve(m, ws); };
      ws.onclose = () => end(opened ? 'dropped' : 'unavailable'); ws.onerror = () => { if (!opened) end('unavailable'); };
    });
  }
  async serve(m, ws) {
    if (!m.id || m.t === 'got') return;
    const old = this.seen.get(m.id); if (old) { if (old.body) this.reply(m.id, old.body); return; }   // déjà reçu : jamais refait, mais son résultat est renvoyé
    const job = { body: null }; this.seen.set(m.id, job); if (this.seen.size > 300) this.seen.delete(this.seen.keys().next().value);
    this.emit('contact', m.t === 'rpc' ? m.rpc?.method : m.name);
    let result;
    try { result = m.t === 'rpc' ? await mcp.handle(m.rpc, { tools: this.agent.tools(), version: this.version, mode: this.agent.mode?.(), call: (n, a) => this.agent.call(n, a) }) : await this.agent.call(m.name, m.arguments || {}); }
    catch (e) { result = { ok: false, error: e.message }; }
    job.body = result; setTimeout(() => { job.body = null; }, 180000).unref?.(); await this.reply(m.id, result);
  }
  // Par la connexion en place, sinon par une requête ordinaire : la liaison a pu changer pendant l'action
  async reply(id, result) {
    const body = JSON.stringify({ t: 'result', id, result }), ws = this.ws;
    if (this.state === 'push' && ws && ws.readyState === 1 && body.length < 900000) try { return ws.send(body); } catch {}
    for (let i = 0; i < 6; i++) { try { const r = await this.fetch(this.url + '/result', { method: 'POST', headers: { 'x-agent-token': this.token, 'content-type': 'application/json' }, body: JSON.stringify({ id, result }) }); if (r.ok) return; } catch {} await sleep(300 * 2 ** i); }
  }
  // Ancien relais : 120 ms pendant l'action, 1,3 s au repos (reste sous le quota gratuit de 100 000 requêtes/jour)
  async poll() {
    let good = false, errs = 0, next = Date.now() + 10 * 60000;
    while (!this.stopped && errs < 3) {
      if (Date.now() > next) return true;                            // retente le push de temps en temps
      try {
        const r = await this.fetch(this.url + '/poll?wait=25', { headers: { 'x-agent-token': this.token }, signal: AbortSignal.timeout(40000) });
        if (r.status === 401 || r.status === 403) { this.set('offline', 'Jeton refusé par le relais'); await this.nap(15000); return false; }
        if (!r.ok) throw new Error('HTTP ' + r.status);
        const d = await r.json(); errs = 0; good = true; this.set('poll');
        const calls = d.calls || (d.call ? [d.call] : []);
        if (calls.length) { this.hot = Date.now() + 25000; for (const c of calls) this.serve({ t: c.rpc ? 'rpc' : 'call', ...c }); }
        else if (!d.held) await this.nap(Date.now() < this.hot ? 120 : 1300);
      } catch { if (this.stopped) return true; errs++; await this.nap(400 * errs); }
    }
    return good && errs < 3;
  }
}
module.exports = { Relay };
