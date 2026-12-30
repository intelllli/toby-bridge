'use strict';
// MCP minimal (JSON-RPC), partagé par le serveur local et le relais.
const { instructions } = require('./muse');
function toContent(result) {
  if (result && result.base64) {
    const { base64, ...meta } = result;
    return { content: [{ type: 'image', data: base64, mimeType: 'image/' + (result.format || 'jpeg') }, { type: 'text', text: JSON.stringify(meta) }], isError: false };
  }
  // Une seule copie du résultat ; une question en attente n'est pas une erreur
  return { content: [{ type: 'text', text: JSON.stringify(result) }], isError: result?.ok === false && result.code !== 'ask' };
}
async function handle(rpc, { tools, call, version, mode }) {
  const id = rpc.id ?? null; const ok = (result) => ({ jsonrpc: '2.0', id, result });
  switch (rpc.method) {
    case 'initialize': return ok({ protocolVersion: rpc.params?.protocolVersion || '2025-06-18', capabilities: { tools: {} }, serverInfo: { name: 'toby-bridge', version }, instructions: instructions(mode) });
    case 'ping': return ok({});
    case 'tools/list': return ok({ tools });
    case 'tools/call': return ok(toContent(await call(rpc.params?.name, rpc.params?.arguments || {})));
    default: return String(rpc.method || '').startsWith('notifications/') ? null : { jsonrpc: '2.0', id, error: { code: -32601, message: 'Méthode inconnue.' } };
  }
}
module.exports = { handle, toContent, instructions };
