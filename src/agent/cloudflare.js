'use strict';
// Crée le relais personnel depuis l'app : la clé Cloudflare sert une fois et n'est jamais enregistrée.
const NAME = 'toby-bridge-relay-v3', API = 'https://api.cloudflare.com/client/v4';
const perms = encodeURIComponent(JSON.stringify([{ key: 'workers_scripts', type: 'edit' }]));
const KEY_URL = `https://dash.cloudflare.com/profile/api-tokens?permissionGroupKeys=${perms}&accountId=*&zoneId=all&name=Toby%20Bridge`;
const SIGNUP_URL = 'https://dash.cloudflare.com/sign-up';
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));

async function createRelay({ key, script, fetchFn = fetch, onStep = () => {}, api = API, account, wait = 3000 }) {
  key = String(key || '').trim(); if (!/^[\w-]{30,}$/.test(key)) throw new Error('Cette clé ne ressemble pas à une clé Cloudflare. Recopie-la en entier.');
  const cf = async (method, p, body, headers = {}) => {
    let r; try { r = await fetchFn(api + p, { method, headers: { authorization: 'Bearer ' + key, ...headers }, body }); } catch { throw new Error('Cloudflare est injoignable. Vérifie ta connexion.'); }
    const j = await r.json().catch(() => ({})); if (r.ok && j.success !== false) return j.result; const e = new Error(j.errors?.[0]?.message || 'HTTP ' + r.status); e.status = r.status; e.cf = j.errors?.[0]?.code; throw e;
  };
  onStep('Je vérifie la clé');
  let accounts; try { accounts = await cf('GET', '/accounts?per_page=50'); } catch (e) { throw e.status ? new Error('Clé refusée par Cloudflare. Recrée-la avec le bouton « Obtenir ma clé ».') : e; }
  if (!accounts?.length) throw new Error('Cette clé ne donne accès à aucun compte Cloudflare.');
  if (accounts.length > 1 && !account) { const e = new Error('Plusieurs comptes Cloudflare : choisis le tien.'); e.accounts = accounts.map((a) => ({ id: a.id, name: a.name })); throw e; }
  const acc = '/accounts/' + (account || accounts[0].id);

  onStep('Je prépare ton adresse');
  let sub; try { sub = (await cf('GET', acc + '/workers/subdomain'))?.subdomain; } catch (e) { if (e.status === 401 || e.status === 403) throw new Error('La clé n’a pas le droit « Workers Scripts : Edit ».'); }
  if (!sub) for (let i = 0; i < 4 && !sub; i++) { const want = 'toby-' + Math.random().toString(36).slice(2, 10); try { sub = (await cf('PUT', acc + '/workers/subdomain', JSON.stringify({ subdomain: want }), { 'content-type': 'application/json' }))?.subdomain || want; } catch (e) { if (i === 3) throw new Error('Cloudflare n’a pas pu créer ton adresse : ' + e.message + '. Ouvre une fois « Workers » dans ton tableau de bord, puis réessaie.'); } }

  onStep('J’installe le relais');
  const list = await cf('GET', acc + '/workers/scripts').catch(() => []); const old = (list || []).find((s) => s.id === NAME);
  const meta = { main_module: 'index.js', compatibility_date: '2025-09-01', keep_bindings: ['secret_text'], bindings: [{ type: 'durable_object_namespace', name: 'ROOM', class_name: 'Room' }], observability: { enabled: false } };
  if (!old?.migration_tag) meta.migrations = { new_tag: 'v1', steps: [{ new_sqlite_classes: ['Room'] }] };
  const form = new FormData(); form.set('metadata', JSON.stringify(meta)); form.set('index.js', new Blob([script], { type: 'application/javascript+module' }), 'index.js');
  await cf('PUT', acc + '/workers/scripts/' + NAME, form);
  await cf('POST', acc + '/workers/scripts/' + NAME + '/subdomain', JSON.stringify({ enabled: true, previews_enabled: false }), { 'content-type': 'application/json' });

  const url = `https://${NAME}.${sub}.workers.dev`; onStep('J’attends que ton adresse réponde (jusqu’à 2 minutes)');
  for (let i = 0; i < 45; i++) { try { const r = await fetchFn(url + '/', { cache: 'no-store' }); if (r.ok && (await r.json()).v === 3) return { url, live: true }; } catch {} await sleep(wait); }
  return { url, live: false };
}
module.exports = { createRelay, KEY_URL, SIGNUP_URL, NAME };
