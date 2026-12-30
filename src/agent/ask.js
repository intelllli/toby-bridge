'use strict';
// Toby ne pose jamais de question sur l'ordinateur. L'action est mise en attente, Muse affiche une carte à boutons
// dans la discussion, et la réponse débloque exactement cette action : rien d'autre, une seule fois, pendant 15 minutes.
const crypto = require('node:crypto');
const { norm, short } = require('./text');
const LIFE = 15 * 60000, NO = /^(refuser|annuler|non)$/;
class Asks {
  constructor() { this.m = new Map(); this.hour = new Map(); }
  // run(index, texte) : ce qui se passe une fois la réponse donnée
  open({ question, options, run, kind = 'accord' }) {
    const now = Date.now(); for (const [k, v] of this.m) if (now - v.at > LIFE || this.m.size > 20) this.m.delete(k);
    const id = crypto.randomBytes(3).toString('hex'); this.m.set(id, { at: now, options, run, question, kind, then: [] });
    return { ok: false, code: 'ask', ask: { id, question: short(question, 400), options }, next: 'Affiche une carte à choix dans la discussion : cette question et exactement ces boutons, sans autre texte. Dès la réponse, appelle answer avec id et choice. N’y réponds jamais toi-même.' };
  }
  // Un enchaînement (do) attend la réponse pour continuer là où il s'était arrêté
  after(id, fn) { this.m.get(id)?.then.push(fn); }
  async answer({ id, choice }) {
    const a = this.m.get(String(id || '')); if (!a || Date.now() - a.at > LIFE) return { ok: false, code: 'expired', error: 'Cette demande n’est plus valable : relance l’action d’origine.' };
    const c = norm(choice); let i = a.options.findIndex((o) => norm(o) === c); if (i < 0 && /^\d+$/.test(c)) i = Number(c) - 1; if (i < 0 && c) { const l = a.options.map((o, k) => (norm(o).startsWith(c) ? k : -1)).filter((k) => k >= 0); if (l.length === 1) i = l[0]; }
    if (i < 0 || i >= a.options.length) return { ok: false, code: 'bad_choice', error: 'Choix non reconnu. Boutons possibles : ' + a.options.join(' / ') };
    this.m.delete(String(id));
    let r = NO.test(norm(a.options[i])) ? { ok: false, code: 'refused', error: a.kind === 'accord' ? 'La personne a refusé. N’insiste pas et ne passe pas par un autre chemin.' : 'Annulé par la personne.' } : await a.run(i, a.options[i]);
    for (const f of a.then) { if (r?.code === 'ask') { this.after(r.ask.id, f); continue; } r = await f(r); }
    return r;
  }
  allow(why) { this.hour.set(why, Date.now() + 3600000); }
  allowed(why) { return (this.hour.get(why) || 0) > Date.now(); }
  clear() { this.m.clear(); this.hour.clear(); }
}
module.exports = { Asks };
