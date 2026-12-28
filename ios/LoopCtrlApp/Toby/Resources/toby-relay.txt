// Toby Bridge Relay v3 — Cloudflare Worker + Durable Object (offre gratuite).
// Le PC garde UNE connexion WebSocket sortante ; chaque appel est poussé dans la milliseconde,
// sans interrogation périodique. Le jeton n'est jamais stocké : seul son empreinte choisit le salon.
import { DurableObject } from 'cloudflare:workers';

const json = (b, s = 200) => new Response(b === undefined ? null : JSON.stringify(b), { status: s, headers: { 'content-type': 'application/json; charset=utf-8', 'cache-control': 'no-store' } });
const hex = async (s) => [...new Uint8Array(await crypto.subtle.digest('SHA-256', new TextEncoder().encode(s)))].map((b) => b.toString(16).padStart(2, '0')).join('');

export default {
  async fetch(req, env) {
    const url = new URL(req.url), p = url.pathname.replace(/\/+$/, '') || '/';
    if (p === '/' && req.method === 'GET') return json({ ok: true, relay: 'toby-bridge', v: 3 });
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

export class Room extends DurableObject {
  constructor(ctx, env) {
    super(ctx, env);
    this.pending = new Map(); this.queue = []; this.pollers = [];
    ctx.setWebSocketAutoResponse(new WebSocketRequestResponsePair('ping', 'pong'));   // maintien gratuit, sans réveiller l'objet
  }
  socket() { return this.ctx.getWebSockets().filter((w) => w.readyState === 1).at(-1); }
  async fetch(req) {
    const p = new URL(req.url).pathname.replace(/\/+$/, '');
    if (p === '/agent') {
      if (req.headers.get('upgrade') !== 'websocket') return json({ ok: false, error: 'WebSocket attendu.' }, 426);
      for (const w of this.ctx.getWebSockets()) try { w.close(4000, 'remplacé'); } catch {}
      const [client, server] = Object.values(new WebSocketPair()); this.ctx.acceptWebSocket(server);
      return new Response(null, { status: 101, webSocket: client });
    }
    if (p === '/poll') return this.poll();
    if (p === '/result') { const b = await req.json(); return json({ ok: this.settle(b.id, b.result) }); }
    if (p === '/health') { const on = this.online(); return json(on ? await this.ask({ t: 'call', name: 'health', arguments: {} }, 8000) : { ok: false, code: 'offline', error: 'Appareil hors ligne.' }); }
    if (req.method !== 'POST') return json({ ok: false, error: 'POST attendu.' }, 405);
    let b; try { b = await req.json(); } catch { return json({ jsonrpc: '2.0', id: null, error: { code: -32700, message: 'JSON invalide.' } }, 400); }
    if (p === '/call') return json(await this.ask({ t: 'call', name: b.name, arguments: b.arguments || {} }));
    return this.mcp(b);
  }
  online() { return !!this.socket() || this.pollers.length > 0 || Date.now() - (this.lastPoll || 0) < 45000; }
  async mcp(rpc) {
    if (String(rpc.method || '').startsWith('notifications/')) return json(undefined, 202);
    if (this.online()) { const r = await this.ask({ t: 'rpc', rpc }); if (r?.jsonrpc) return json(r); return json({ jsonrpc: '2.0', id: rpc.id ?? null, result: { content: [{ type: 'text', text: JSON.stringify(r) }], isError: true } }); }
    // PC éteint : on répond quand même vite et clairement
    const id = rpc.id ?? null;
    if (rpc.method === 'initialize') return json({ jsonrpc: '2.0', id, result: { protocolVersion: rpc.params?.protocolVersion || '2025-06-18', capabilities: { tools: {} }, serverInfo: { name: 'toby-bridge', version: '3' } } });
    if (rpc.method === 'ping') return json({ jsonrpc: '2.0', id, result: {} });
    if (rpc.method === 'tools/list') return json({ jsonrpc: '2.0', id, result: { tools: (await this.ctx.storage.get('tools')) || [] } });
    return json({ jsonrpc: '2.0', id, result: { content: [{ type: 'text', text: '{"ok":false,"code":"offline","error":"L’appareil est éteint ou Toby est fermé."}' }], isError: true } });
  }
  ask(msg, timeout = 120000) {
    msg.id = crypto.randomUUID();
    return new Promise((resolve) => {
      const t = setTimeout(() => { this.pending.delete(msg.id); this.queue = this.queue.filter((q) => q.id !== msg.id); resolve({ ok: false, code: 'timeout', error: 'L’appareil n’a pas répondu à temps.' }); }, timeout);
      this.pending.set(msg.id, { resolve, t, ws: false });
      const w = this.socket();
      if (w) { try { w.send(JSON.stringify(msg)); this.pending.get(msg.id).ws = true; return; } catch {} }
      this.queue.push(msg); this.flush();
    });
  }
  settle(id, result) { const p = this.pending.get(id); if (!p) return false; clearTimeout(p.t); this.pending.delete(id); p.resolve(result); return true; }
  // Repli si un proxy d'entreprise bloque les WebSockets : la requête reste ouverte jusqu'à 25 s
  poll() {
    this.lastPoll = Date.now();
    if (this.queue.length) return json({ calls: this.queue.splice(0), held: true });
    return new Promise((resolve) => {
      const e = { done: (b) => { clearTimeout(e.t); this.pollers = this.pollers.filter((x) => x !== e); this.lastPoll = Date.now(); resolve(json(b)); } };
      e.t = setTimeout(() => e.done({ call: null, held: true }), 25000); this.pollers.push(e);
    });
  }
  flush() { if (this.queue.length && this.pollers.length) this.pollers[0].done({ calls: this.queue.splice(0), held: true }); }
  async webSocketMessage(ws, data) {
    let m; try { m = JSON.parse(data); } catch { return; }
    if (m.t === 'result') this.settle(m.id, m.result);
    else if (m.t === 'hello' && Array.isArray(m.tools)) await this.ctx.storage.put('tools', m.tools);
  }
  webSocketClose() { this.lost(); }
  webSocketError() { this.lost(); }
  lost() { if (this.socket()) return; for (const [id, p] of this.pending) if (p.ws) this.settle(id, { ok: false, code: 'dropped', error: 'Connexion à l’appareil coupée pendant l’action : vérifie l’état avant de recommencer.' }); }
}
