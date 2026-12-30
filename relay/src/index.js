// Toby Bridge Relay v4 — Cloudflare Worker + Durable Object (offre gratuite).
// Le PC garde UNE connexion WebSocket sortante ; chaque appel est poussé dans la milliseconde,
// sans interrogation périodique. Le jeton n'est jamais stocké : seul son empreinte choisit le salon.
// Une coupure courte est invisible pour Muse : l'appel attend que l'appareil revienne, et n'est exécuté qu'une fois.
import { DurableObject } from 'cloudflare:workers';

const json = (b, s = 200) => new Response(b === undefined ? null : JSON.stringify(b), { status: s, headers: { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' } });
const hex = async (s) => [...new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(s)))].map((b) => b.toString(16).padStart(2, '0')).join('');

export default {
  async fetch(req, env) {
    const url = new URL(req.url), p = url.pathname.replace(/\/+$/, '') || '/';
    if (p === '/' && req.method === 'GET') return json({ ok: true, relay: 'toby-bridge', v: 4 });
    const agent = p === '/agent' || p === '/poll' || p === '/result';
    if (!agent && p !== '/mcp' && p !== '/call' && p !== '/health') return json({ ok: false, error: 'Route inconnue.' }, 404);
    const token = agent ? req.headers.get('x-agent-token') : (req.headers.get('authorization') || '').replace(/^Bearer\s+/i, '');
    if (!token || token.length < 32) return json({ ok: false, error: 'Jeton invalide.' }, 401);
    const h = await hex(token);
    // Optionnel : n'accepter que ton PC (wrangler secret put TOKEN_SHA256)
    if (env.TOKEN_SHA256 && env.TOKEN_SHA256.toLowerCase() !== h) return json({ ok: false, error: 'Jeton refusé.' }, 403);
    return env.ROOM.get(env.ROOM.idFromName(h)).fetch(req);
  }
};

const RETURN = 20000;                                    // délai laissé à l'appareil pour revenir après une coupure
const BEAT = 8000;                                       // au-delà, on envoie des espaces : le JSON reste valide et la connexion reste ouverte
export class Room extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.pending = new Map(); this.queue = []; this.pollers = []; this.waiters = []; this.gone = 0; this.about = null;
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair('ping', 'pong'));   // maintien gratuit, sans réveiller l'objet
  }
  socket() { return this.ctx.getWebSockets().filter((w) => w.readyState === 1).at(-1); }
  async fetch(req) {
    const p = new URL(req.url).pathname.replace(/\/+$/, '');
    if (p === '/agent') {
      if (req.headers.get('upgrade') !== 'websocket') return json({ ok: false, error: 'WebSocket attendu.' }, 426);
      for (const w of this.ctx.getWebSockets()) try { w.close(4000, 'remplacé'); } catch {}
      const [client, server] = Object.values(new WebSocketPair()); this.ctx.acceptWebSocket(server); this.back(server);
      return new Response(null, { status: 101, webSocket: client });
    }
    if (p === '/poll') return this.poll();
    if (p === '/result') { const b = await req.json(); return json({ ok: this.settle(b.id, b.result) }); }
    if (p === '/health') { const on = await this.here(); return json(on ? await this.ask({ t: 'call', name: 'health', arguments: {} }, 8000) : { ok: false, code: 'offline', error: 'Appareil hors ligne.' }); }
    if (req.method !== 'POST') return json({ ok: false, error: 'POST attendu.' }, 405);
    let b; try { b = await req.json(); } catch { return json({ jsonrpc: '2.0', id: null, error: { code: -32700, message: 'JSON invalide.' } }, 400); }
    if (p === '/call') return this.hold(this.ask({ t: 'call', name: b.name, arguments: b.arguments || {} }));
    return this.mcp(b);
  }
  online() { return !!this.socket() || this.pollers.length > 0 || Date.now() - (this.lastPoll || 0) < 45000; }
  // Coupé il y a peu ? On attend son retour au lieu de répondre « hors ligne »
  here() { if (this.online()) return true; const left = this.gone + RETURN - Date.now(); return left > 0 && new Promise((r) => { const t = setTimeout(() => r(this.online()), left); this.waiters.push(() => { clearTimeout(t); r(true); }); }); }
  back(ws) { this.gone = 0; for (const f of this.waiters.splice(0)) f(); for (const p of this.pending.values()) try { ws.send(JSON.stringify(p.msg)); p.ws = true; } catch {} }   // l'appareil ignore les ordres qu'il a déjà reçus
  async info() { return (this.about ||= (await this.ctx.storage.get('about')) || {}); }
  // Réponse longue : l'en-tête part tout de suite, puis un espace de temps en temps, puis le résultat
  async hold(work) {
    let t; const first = await Promise.race([work, new Promise((r) => { t = setTimeout(() => r(this), BEAT); })]); clearTimeout(t); if (first !== this) return json(first);
    const enc = new TextEncoder(); let beat;
    return new Response(new ReadableStream({ start: (c) => { c.enqueue(enc.encode(' ')); beat = setInterval(() => { try { c.enqueue(enc.encode(' ')); } catch { clearInterval(beat); } }, BEAT); work.then((r) => { clearInterval(beat); try { c.enqueue(enc.encode(JSON.stringify(r))); c.close(); } catch {} }); }, cancel: () => clearInterval(beat) }), { headers: { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' } });
  }
  async mcp(rpc) {
    const id = rpc.id ?? null, m = String(rpc.method || ''), ok = (result) => ({ jsonrpc: '2.0', id, result }), fail = (r) => ok({ content: [{ type: 'text', text: JSON.stringify(r) }], isError: true });
    if (m.startsWith('notifications/')) return json(undefined, 202);
    // Muse refait la poignée de main à chaque appel : le relais y répond seul, sans déranger l'appareil
    if (m === 'ping') return json(ok({}));
    const a = await this.info();
    if (m === 'initialize') return json(ok({ protocolVersion: rpc.params?.protocolVersion || '2025-06-18', capabilities: { tools: {} }, serverInfo: { name: 'toby-bridge', version: a.v || '4' }, ...(a.instructions ? { instructions: a.instructions } : {}) }));
    if (m === 'tools/list') return json(ok({ tools: a.tools || (await this.ctx.storage.get('tools')) || [] }));
    if (!(await this.here())) return json(fail({ ok: false, code: 'offline', error: 'L’ordinateur est éteint, en veille, ou Toby est fermé. Dis-le à la personne et arrête-toi là.' }));
    return this.hold(this.ask({ t: 'rpc', rpc }).then((r) => (r?.jsonrpc ? r : fail(r))));
  }
  ask(msg, timeout = 120000) {
    msg.id = crypto.randomUUID();
    return new Promise((resolve) => {
      const t = setTimeout(() => { this.pending.delete(msg.id); this.queue = this.queue.filter((q) => q.id !== msg.id); resolve({ ok: false, code: 'timeout', error: 'L’appareil n’a pas répondu à temps. Renvoie exactement le même appel : Toby te rendra le résultat sans refaire l’action.' }); }, timeout);
      this.pending.set(msg.id, { resolve, t, msg, ws: false });
      const w = this.socket();
      if (w) { try { w.send(JSON.stringify(msg)); this.pending.get(msg.id).ws = true; return; } catch {} }
      this.queue.push(msg); this.flush();
    });
  }
  settle(id, result) { const p = this.pending.get(id); if (!p) return false; clearTimeout(p.t); this.pending.delete(id); this.queue = this.queue.filter((q) => q.id !== id); p.resolve(result); return true; }
  // Repli si un proxy d'entreprise bloque les WebSockets : la requête reste ouverte jusqu'à 25 s
  poll() {
    this.lastPoll = Date.now();
    if (this.queue.length) return json({ calls: this.queue.splice(0), held: true });
    return new Promise((resolve) => {
      const e = { done: (b) => { clearTimeout(e.t); this.pollers = this.pollers.filter((x) => x !== e); this.lastPoll = Date.now(); resolve(json(b)); } };
      e.t = setTimeout(() => e.done({ call: null, held: true }), 25000); this.pollers.push(e); for (const f of this.waiters.splice(0)) f();
    });
  }
  flush() { if (this.queue.length && this.pollers.length) this.pollers[0].done({ calls: this.queue.splice(0), held: true }); }
  async webSocketMessage(ws, data) {
    let m; try { m = JSON.parse(data); } catch { return; }
    if (m.t === 'result') { this.settle(m.id, m.result); try { ws.send(JSON.stringify({ t: 'got', id: m.id })); } catch {} }
    else if (m.t === 'hello' && Array.isArray(m.tools)) { const n = { v: m.v, tools: m.tools, instructions: m.instructions }; if (JSON.stringify(n) !== JSON.stringify(await this.info())) { this.about = n; await this.ctx.storage.put('about', n); } }
  }
  webSocketClose() { this.lost(); }
  webSocketError() { this.lost(); }
  lost() {
    if (this.socket()) return; this.gone = Date.now(); const ids = [...this.pending].filter(([, p]) => p.ws).map(([id]) => id);
    setTimeout(() => { if (this.socket() || !this.gone) return; for (const id of ids) this.settle(id, { ok: false, code: 'dropped', error: 'L’ordinateur s’est déconnecté pendant l’action et n’est pas revenu. Renvoie exactement le même appel quand il est de retour : Toby ne le fera pas deux fois.' }); }, RETURN);
  }
}
