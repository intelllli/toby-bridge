'use strict';
// Envoyer un message en un seul appel : trouver la conversation, écrire, joindre, envoyer, vérifier.
// Rien ne part sans destinataire confirmé et texte relu ; rien ne part deux fois.
const { norm, bare, rank, short, sleep, toks } = require('./text');
const APPS = {
  teams: { label: 'Teams', win: /^(ms-)?teams(\.exe)?$|^microsoft teams/i, key: 'ctrl+enter' }, slack: { label: 'Slack', win: /^slack/i, quick: 'ctrl+k' }, discord: { label: 'Discord', win: /^discord/i, quick: 'ctrl+k' }, whatsapp: { label: 'WhatsApp', win: /^whatsapp/i },
  telegram: { label: 'Telegram', win: /^telegram/i }, signal: { label: 'Signal', win: /^signal/i }, messenger: { label: 'Messenger', win: /^messenger/i }
};
const SEARCH = /recherch|search/, SEND = /^(envoyer|send)( (le |un |votre )?message)?( now| maintenant)?( ?\(.*\))?$/, WRITE = /message|repon|reply|ecri|saisi|tape|type|comment|discut/;
const inRect = (a, b, m = 4) => a.x >= b.x - m && a.y >= b.y - m && a.x + a.w <= b.x + b.w + m && a.y + a.h <= b.y + b.h + m;
const edit = (i) => /^(edit|document|combobox)$/.test(i.role);
const names = (l) => { const q = l.map((x) => '« ' + x + ' »'); return q.length > 1 ? q.slice(0, -1).join(', ') + ' et ' + q.at(-1) : q[0] || ''; };
const clock = () => new Date().toLocaleTimeString('fr-FR', { hour: '2-digit', minute: '2-digit' });

// Lignes de conversations, avec leur vrai titre : le premier texte à l'intérieur de la ligne (hors initiales d'avatar et statut), pas l'aperçu du dernier message
const SKIP = /^(non lus?|unread|epinglee?|pinned|disponible|available|absente?|away|occupee?|busy|en ligne|online|hors ligne|offline|ne pas deranger|do not disturb|\d+)$/;
function rows(items) {
  const out = [];
  items.forEach((r, k) => {
    if (!/^(treeitem|listitem|row|cell|link|button|tab)$/.test(r.role) || r.disabled || !r.name) return; let title = '';
    for (let j = k + 1; j < items.length && j < k + 16; j++) {
      const t = items[j]; if (r.w > 0 && t.w > 0 && !inRect(t, r)) { if (t.role !== 'text') break; continue; } const x = t.name.trim();
      if (t.role !== 'text' || !bare(x) || SKIP.test(norm(x)) || /^\p{Lu}{1,3}$/u.test(x) || !norm(r.name).includes(norm(x))) continue; title = x; break;
    }
    out.push({ ref: r.ref, role: r.role, name: r.name.trim(), title: title || r.name.trim(), sure: !!title, y: r.y });
  });
  return out;
}
function choose(list, want) {
  // Le nom complet de la ligne ne sert que s'il commence par le nom cherché : l'aperçu d'un message peut citer n'importe qui
  const l = list.map((r) => { const t = rank(r.title, want), n = rank(r.name, want); return t >= 70 || n < 90 ? { ...r, score: r.sure ? t : Math.max(t, n) } : { ...r, title: r.sure ? want : r.title, score: 85 }; }).filter((r) => r.score >= 40);
  const row = l.filter((r) => !/^(button|link|tab)$/.test(r.role)), pool = (row.some((r) => r.score >= 70) || !l.some((r) => r.score >= 70) ? row : l).sort((a, b) => b.score - a.score); if (!pool.length) return { none: true };
  // Une même conversation peut apparaître deux fois (liste et résultats de recherche) : on la compte une fois.
  // Deux lignes de la MÊME liste avec le même titre mais un contenu différent sont deux homonymes.
  const top = pool[0].score, groups = new Map(); for (const r of pool.filter((x) => x.score === top)) { const k = bare(r.title); groups.set(k, [...(groups.get(k) || []), r]); }
  const same = [...groups.values()].flatMap((g) => { const l = []; for (const r of g) if (!l.some((x) => x.name === r.name || x.role !== r.role)) l.push(r); return l.map((r) => ({ ...r, label: short(l.length > 1 ? r.name : r.title, 60) })); });
  if (top >= 70 && same.length === 1) return { hit: same[0] };
  return { many: same, weak: top < 70 };
}
const composer = (items) => items.filter((i) => edit(i) && !i.disabled && i.w > 60 && !SEARCH.test(norm(i.name)) && !/^filtr/.test(norm(i.name))).map((i) => ({ i, s: (WRITE.test(norm(i.name)) ? 1e6 : 0) + i.y })).sort((a, b) => b.s - a.s)[0]?.i;
const shown = (items, text, field) => { const b = bare(text), n = (k) => (k ? items.filter((i) => !edit(i) && !(field && inRect(i, field)) && bare(i.name).includes(k)).length : 0); return [n(b.slice(0, 60)), n(b.slice(0, 18))]; };

// La discussion en texte : tout ce qui est écrit au-dessus du champ de message, dans l'ordre de lecture
function transcript(items, f, count = 40) {
  const l = items.filter((i) => i.role === 'text' && i.w > 0 && i.h > 0 && i.x >= f.x - 60 && i.x < f.x + f.w + 60 && i.y + i.h <= f.y + 4 && bare(i.name)).sort((a, b) => a.y - b.y || a.x - b.x), out = []; let y = null;
  for (const i of l) { const t = i.name.trim(); if (y !== null && Math.abs(i.y - y) < 7) { if (!out.at(-1).endsWith(t)) out[out.length - 1] += ' ' + t; } else { out.push(t); y = i.y; } }
  return out.slice(-Math.min(200, Math.max(1, count)));
}

class Messenger {
  constructor(agent) { this.a = agent; this.sent = []; this.mine = new Map(); }
  E(op, x, t) { return this.a.engine.call(op, x, t); }
  // Une ligne du journal par étape, sans jamais y écrire le texte du message
  async step(label, fn) { const e = { at: Date.now(), tool: 'send_message', text: label, depth: 1 }, t = performance.now(); this.a.hooks.log({ ...e, state: 'run' }); let r; try { r = await fn(); } catch (x) { r = { ok: false, error: x.message }; } this.a.hooks.log({ ...e, state: r?.ok === false ? 'err' : 'ok', ms: Math.round(performance.now() - t), error: r?.error }); this.a.point(r, label); return r; }

  async send(o, epoch) {
    const list = [...new Set([].concat(o.to || []).map((x) => String(x).trim()).filter(Boolean))]; if (list.length < 2) return this.one({ ...o, to: list[0] }, epoch);
    if (list.length > 20) return { ok: false, sent: false, error: '20 destinataires maximum par appel.' };
    return this.all(o, list, [], epoch);
  }
  // Plusieurs destinataires : un à la fois. Si l'un d'eux est ambigu, la suite reprend après la réponse.
  async all(o, list, results, epoch) {
    while (results.length < list.length) {
      const to = list[results.length], r = await this.one({ ...o, to }, epoch);
      if (r.code === 'ask') { this.a.asks.after(r.ask.id, (y) => this.all(o, list, [...results, { to, ...y }], this.a.epoch)); return r; }
      results = [...results, { to, ...r }]; if (r.code === 'paused') break;
    }
    const ok = results.filter((r) => r.sent), ko = list.filter((t) => !ok.some((r) => r.to === t));
    return { ok: !ko.length, sent: ok.length, results: results.map(({ to, ok: k, sent, conversation, at, error, code }) => ({ to, ok: k, sent: !!sent, ...(conversation ? { conversation, at } : {}), ...(error ? { error, code } : {}) })), ...(ko.length ? { error: 'Pas envoyé à ' + ko.join(', ') + '.' } : {}), say: (ok.length ? 'Envoyé à ' + clock() + ' à ' + names(ok.map((r) => r.conversation || r.to)) + '.' : '') + (ko.length ? (ok.length ? ' ' : '') + 'Pas envoyé à ' + names(ko) + '.' : '') };
  }
  async one(o, epoch) {
    const to = String(o.to || '').trim(), text = String(o.message || '').replace(/\r\n?/g, '\n').trim(), files = o.files || [], key = norm(o.app || 'teams'), app = APPS[key] || { label: o.app, win: new RegExp('^' + key.replace(/[^a-z0-9]+/g, '.*'), 'i') };
    if (!o.read && (!to || (!text && !files.length))) return { ok: false, code: 'bad_args', error: 'Il faut to, et message ou un fichier.' };
    const left = (n = 0) => 95000 - (Date.now() - t0) > n, t0 = Date.now(), live = () => epoch === this.a.epoch && !this.a.paused;
    const stop = (error, x = {}) => ({ ok: false, sent: false, to, error, ...x }), print = (conv) => [key, bare(conv), bare(text), text.length, files.join('|')].join('#');
    const again = (conv) => { const p = print(conv), s = !o.read && !o.again && this.sent.find((x) => x.p === p && Date.now() - x.t < 600000); return s && { ...s.r, already: true, say: 'Déjà envoyé à ' + s.r.at + ' dans « ' + s.r.conversation + ' », je ne l’ai pas renvoyé.' }; };
    let dup = again(to); if (dup) return dup;

    // 1. l'app, prête à servir
    let win, items = []; const pickWin = async () => { const l = ((await this.E('windows')).windows || []).filter((w) => app.win.test(w.app) && w.title && !w.dialog); return l.map((w) => ({ w, s: rank(w.title.split(/\s?[|–—]\s|\s-\s/)[/\|/.test(w.title) ? 1 : 0] || w.title, to) + (/\|/.test(w.title) ? 20 : 0) + (/^(conversation|chat|discussion)/.test(norm(w.title)) ? 10 : 0) })).sort((a, b) => b.s - a.s)[0]?.w; };
    const look = async () => { const r = await this.E('items', { window: win.id }, 60000); if (r.ok) { items = r.items; win = { ...win, title: r.window.title }; } return r; };
    win = await pickWin();
    if (!win) { const r = await this.step('Ouvre ' + app.label, () => this.a.openApp({ app: key })); if (!r.ok) return stop(app.label + ' ne s’ouvre pas : ' + r.error); for (let i = 0; i < 60 && !(win = await pickWin()) && live(); i++) await sleep(250); if (!win) win = r.window; if (!win) return stop(app.label + ' s’est lancé, mais sa fenêtre n’apparaît pas.'); }
    await this.step('Lit ' + app.label, async () => { let r; for (let i = 0; i < 24 && live() && left(60000); i++) { r = await look(); if (r.ok && (composer(items) || rows(items).filter((x) => /item|row/.test(x.role)).length > 2 || items.some((x) => edit(x) && SEARCH.test(norm(x.name))))) return r; if (r.code === 'no_permission' || r.code === 'elevated') return r; await sleep(400); } return r?.ok ? { ok: false, error: app.label + ' ne montre pas encore ses conversations.' } : r; });

    if (o.read && !to) return { ok: true, app: app.label, conversations: rows(items).filter((x) => /item|row|cell/.test(x.role) && !x.off).slice(0, 30).map((x) => (x.name === x.title ? x.title : short(x.name, 200))) };

    // 2. la bonne conversation
    // Teams : « Conversation | Nom | Microsoft Teams ». Ailleurs : « Nom (MD) - Espace - Slack ».
    const parts = (t) => (/\|/.test(t) ? t.split('|') : t.split(/\s[-–—]\s/)).map((x) => x.trim().replace(/\s*\((md|dm|canal|channel|priv\w*)\)$/i, '').replace(/^[@#]\s?/, '')).filter(Boolean), titles = () => parts(win.title), openNow = (want, min) => titles().some((x) => rank(x, want) >= min && bare(x)) || items.some((i) => { const f = composer(items); return f && /^(group|text|button|heading|custom|link)$/.test(i.role) && i.y < f.y - 60 && i.y < win0y(items) + 260 && i.x >= f.x - 40 && rank(i.name, want) >= Math.max(min, 95); });
    let conv = titles().find((x) => rank(x, to) >= 100);
    if (!conv) {
      const ask = (question, l) => this.a.asks.open({ kind: 'choix', question, options: [...l.map((x) => x.label), 'Annuler'], run: (i) => this.one({ ...o, to: l[i].title, row: l[i].name }, this.a.epoch) });
      const exact = (c) => (o.row && c.many ? c.many.find((x) => x.name === o.row) || c.many.find((x) => bare(x.title) === bare(to)) : null);
      let c = choose(rows(items), to), hit = c.hit || exact(c);
      if (!hit && !(c.many && !c.weak)) {
        let q = items.find((i) => edit(i) && SEARCH.test(norm(i.name)));
        if (!q && app.quick) {                                             // Slack, Discord : la recherche n'existe qu'une fois ouverte au clavier
          const old = new Set(items.filter(edit).map((i) => i.name + i.y)); await this.step('Ouvre la recherche', () => this.E('key', { window: win.id, keys: app.quick, allowFlash: this.a.flashOk() })); await sleep(350); await look(); q = items.find((i) => edit(i) && !old.has(i.name + i.y));
        }
        if (q) {
          const r = await this.step('Cherche « ' + short(to, 40) + ' »', () => this.E('set', { ref: q.ref, text: to, keys: true, allowFlash: this.a.flashOk() })); let calm = 0, was = '';
          for (let i = 0; r.ok && i < 16 && live() && left(45000); i++) { await sleep(i ? 350 : 500); await look(); const n = choose(rows(items).filter((x) => !(q.x <= x.x && q.y === x.y)), to), k = JSON.stringify((n.hit ? [n.hit] : n.many || []).map((x) => x.name)); if (!n.none) c = n; hit = n.hit || exact(n); if (k === was && !n.none) { if (++calm > 0 && (hit || i > 3)) break; } else calm = 0; was = k; }
          if (!hit) { const z = items.find((i) => edit(i) && SEARCH.test(norm(i.name))); if (z) await this.E('set', { ref: z.ref, text: '', allowFlash: false }); }
        }
      }
      if (!live()) return stop('Interrompu avant l’envoi.', { code: 'paused' });
      if (!hit && c.many) return ask(c.weak ? 'Je ne trouve pas « ' + to + ' » dans ' + app.label + '. Tu voulais dire :' : 'Plusieurs conversations correspondent à « ' + to + ' ». Laquelle ?', c.many.slice(0, 5));
      if (!hit) return stop('Aucune conversation « ' + to + ' » dans ' + app.label + '.', { code: 'not_found', visible: rows(items).filter((x) => x.sure).slice(0, 12).map((x) => x.title) });
      const k = await this.step('Ouvre « ' + short(hit.title, 40) + ' »', () => this.E('click', { ref: hit.ref })); if (!k.ok) return stop('Je n’arrive pas à ouvrir « ' + hit.title + ' » : ' + k.error);
      for (let i = 0; i < 30 && !conv && live(); i++) { await sleep(i < 5 ? 80 : 180); const w = (await this.E('windows', { only: win.id })).windows?.find((x) => x.id === win.id); if (w) win = { ...win, title: w.title }; conv = titles().find((x) => rank(x, hit.title) >= 95) || (i > 6 && titles().find((x) => rank(x, hit.title) >= 90)) || undefined; if (!conv && (i === 3 || i % 8 === 7)) { await look(); if (openNow(hit.title, 95)) conv = hit.title; } }
      if (!conv) return stop('Destinataire non confirmé : la fenêtre affiche « ' + short(win.title, 80) + ' ». Rien n’a été envoyé.', { code: 'unconfirmed' });
      items = [];
    }
    dup = again(conv); if (dup) return dup;
    if (o.read) {                                                          // lecture seule : on attend que la discussion se stabilise
      let l = [], was = ''; for (let i = 0; i < 14 && live(); i++) { await sleep(i ? 300 : 150); await look(); const f = composer(items); if (!f) continue; l = transcript(items, f, o.count); const k = l.join('\n'); if (l.length > 1 && k === was) break; was = k; }
      return l.length ? { ok: true, app: app.label, conversation: conv, text: l.join('\n').slice(-12000) } : stop('La discussion « ' + conv + ' » ne montre aucun texte.', { code: 'empty' });
    }

    // 3. écrire, une seule fois, dans un champ propre
    let f; for (let i = 0; i < 20 && !(f = composer(items)) && live(); i++) { if (i) await sleep(250); await look(); } if (!f) return stop('Je ne trouve pas le champ de message.');
    const people = items.map((i) => /(\d+)\s+(participants?|membres?|members?|people|personnes)\b/i.exec(i.name)?.[1]).find(Boolean), base = shown(items, text, f);
    const cur = await this.E('read', { ref: f.ref }), draft = cur.ok && !cur.empty && bare(cur.text) !== bare(text) && !(this.mine.get(win.id) || []).some((m) => bare(cur.text).includes(m)) ? cur.text : '';   // un brouillon à toi : mis de côté, puis remis
    if (text) {
      this.mine.set(win.id, [...(this.mine.get(win.id) || []).slice(-4), bare(text).slice(0, 80)]);
      const w = await this.step('Écrit ' + text.length + ' caractères', () => this.E('set', { ref: f.ref, text, append: false, allowFlash: this.a.flashOk() }, 60000));
      if (!w.ok) return stop(w.error, { code: w.code }); if (!w.verified) return stop('Le texte est tapé, mais je ne peux pas le relire : vérifie avec screenshot, puis envoie avec ui_invoke « Envoyer ».', { code: 'unverified' });
    } else if (draft) await this.E('set', { ref: f.ref, text: '', append: false, allowFlash: this.a.flashOk() });
    const pre = files.length && !text ? (await this.E('read', { ref: f.ref })).text : undefined;                     // contenu avant le fichier, pour savoir ensuite s'il est parti
    if (files.length) {
      const p = await this.step('Joint ' + files.map((x) => x.split(/[\\/]/).pop()).join(', '), () => this.E('paste', { ref: f.ref, files, allowFlash: this.a.flashOk() }, 60000)); if (!p.ok) return stop(p.error, { code: p.code }); if (!p.attached) return stop('Je ne vois pas la pièce jointe dans ' + app.label + ' : rien n’a été envoyé.', { code: 'unverified' });
    }
    if (o.send === false) return { ok: true, sent: false, prepared: true, conversation: conv, say: 'Message prêt dans « ' + conv + ' », pas encore envoyé.' };

    // 4. envoyer : dernier contrôle juste avant, puis preuve que c'est parti
    if (!live()) return stop('Interrompu avant l’envoi : le message attend dans le champ.', { code: 'paused' });
    const now = (await this.E('windows', { only: win.id })).windows?.find((x) => x.id === win.id)?.title || win.title; if (parts(now).length > 1 && titles().some((x) => rank(x, conv) >= 90) && !parts(now).some((x) => rank(x, conv) >= 90)) return stop('La conversation a changé pendant l’écriture (« ' + short(now, 60) + ' ») : rien n’a été envoyé.', { code: 'unconfirmed' });
    const button = () => items.filter((i) => /button/.test(i.role) && SEND.test(norm(i.name))).sort((a, b) => Math.hypot(a.x - f.x - f.w, a.y - f.y) - Math.hypot(b.x - f.x - f.w, b.y - f.y))[0];
    if (files.length || !button()) for (let i = 0; i < 80 && live() && left(12000); i++) { await look(); const b = button(); if (b && !b.disabled && !items.some((x) => x.role === 'progress' && !x.off)) break; if (!b && !files.length && i > 2) break; await sleep(400); }   // un fichier qui monte grise le bouton
    f = composer(items) || f;
    // Parti = le texte a quitté le champ, et le fichier a quitté la zone de rédaction
    const stems = files.map((x) => norm(x.split(/[\\/]/).pop())), chip = () => items.some((i) => !i.off && i.y > f.y - 240 && i.y < f.y + f.h + 140 && stems.some((x) => norm(i.name).includes(x))), had = files.length > 0 && chip(), full = files.length > 0 && !text && (await this.E('read', { ref: f.ref })).text !== pre;
    const left_ = async (ms) => { for (const end = Date.now() + ms; ; ) { const r = await this.E('read', { ref: f.ref }); let ok = !r.ok || r.empty || (text ? !bare(r.text).includes(bare(text).slice(0, 40)) : !full || r.text === pre); if (ok && had) { await look(); f = composer(items) || f; ok = !chip(); } if (ok) return true; if (Date.now() > end) return false; await sleep(120); } };
    const b = button(); let s = b ? await this.step('Envoie', () => this.E('click', { ref: b.ref })) : { ok: false }, gone = s.ok && (await left_(3500));
    if (!gone && text) { await look(); if (shown(items, text, composer(items) || f)[0] > base[0]) gone = true; }       // déjà parti : surtout pas de deuxième envoi
    if (!gone && live()) { f = composer(items) || f; s = await this.step('Envoie au clavier', () => this.E('key', { ref: f.ref, keys: app.key || 'enter', allowFlash: this.a.flashOk() })); gone = s.ok && (await left_(3500)); }
    if (!gone) return stop('Message écrit, mais ' + app.label + ' ne l’a pas envoyé : il attend dans le champ.', { code: 'unsent' });
    const at = clock(); let confirmed = false;
    await this.step('Vérifie l’envoi', async () => { for (let i = 0; i < 12 && !confirmed && left(4000); i++) { await sleep(i ? 300 : 200); await look(); const n = shown(items, text, composer(items) || f); confirmed = text ? n[0] > base[0] || n[1] > base[1] : had || full; if (!text) break; } return { ok: true }; });
    let back = false; if (draft && live()) { const z = composer(items) || f, w = await this.step('Remet ton brouillon', () => this.E('set', { ref: z.ref, text: draft, append: false, allowFlash: this.a.flashOk() })); back = !!w.ok; }
    const r = { ok: true, sent: true, confirmed, app: app.label, conversation: conv, ...(people > 1 ? { participants: Number(people) } : {}), at, ...(draft ? { draftRestored: back, ...(back ? {} : { draft }) } : {}), say: 'Envoyé à ' + at + ' dans « ' + conv + ' »' + (people > 1 ? ' (' + people + ' participants)' : '') + (confirmed ? ', vérifié dans ' + app.label + '.' : '. Je ne l’ai pas vu apparaître dans la discussion.') };
    this.sent.push({ p: print(conv), t: Date.now(), r }, { p: print(to), t: Date.now(), r }); this.sent = this.sent.slice(-60); return r;
  }
}
const win0y = (items) => Math.min(...items.filter((i) => i.h > 0 && !i.off).map((i) => i.y));
module.exports = { Messenger, rows, choose, composer, shown, transcript };
