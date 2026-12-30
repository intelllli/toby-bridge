'use strict';
// Serveur MCP local, 127.0.0.1 uniquement, jeton obligatoire.
const http = require('node:http');
const crypto = require('node:crypto');
const mcp = require('./mcp');
const same = (a, b) => { const h = (s) => crypto.createHash('sha256').update(String(s || '')).digest(); return crypto.timingSafeEqual(h(a), h(b)); };
function startServer({ port = 9477, token, agent, version, onError }) {
  const srv = http.createServer((req, res) => {
    const send = (s, b) => { res.writeHead(s, { 'content-type': 'application/json; charset=utf-8' }); res.end(b === undefined ? '' : JSON.stringify(b)); };
    if (!/^(127\.0\.0\.1|localhost)(:\d+)?$/.test(req.headers.host || '')) return send(403, { ok: false, error: 'Hôte refusé.' });
    if (!same((req.headers.authorization || '').replace(/^Bearer\s+/i, ''), token)) return send(401, { ok: false, error: 'Jeton invalide.' });
    if (req.method === 'GET' && req.url === '/health') return agent.call('health').then((r) => send(200, r));
    if (req.method !== 'POST' || req.url !== '/mcp') return send(req.url === '/mcp' ? 405 : 404, { ok: false, error: 'Route inconnue.' });
    const parts = []; let n = 0;
    req.on('data', (c) => { n += c.length; if (n > 4e6) req.destroy(); else parts.push(c); });
    req.on('end', async () => {
      let rpc; try { rpc = JSON.parse(Buffer.concat(parts).toString('utf8')); } catch { return send(400, { jsonrpc: '2.0', id: null, error: { code: -32700, message: 'JSON invalide.' } }); }
      const r = await mcp.handle(rpc, { tools: agent.tools(), version, mode: agent.mode?.(), call: (a, b) => agent.call(a, b) }); r ? send(200, r) : send(202);
    });
  });
  srv.on('error', (e) => onError?.(e)); srv.listen(port, '127.0.0.1'); return srv;
}
module.exports = { startServer };
