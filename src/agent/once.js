'use strict';
// Le connecteur de Muse peut renvoyer le même ordre (coupure, délai dépassé). Il n'est exécuté qu'une fois :
// le doublon reçoit le résultat du premier. again:true pour répéter volontairement.
class Once {
  constructor(reads) { this.reads = reads; this.m = new Map(); this.turn = 0; }
  run(name, args, fn) {
    if (this.reads.has(name)) return fn();
    const { again, ...rest } = args || {}, key = name + JSON.stringify(rest), now = Date.now(), e = this.m.get(key);
    if (e && !again) {
      const age = e.end ? now - e.end : 0, last = e.turn === this.turn;                     // aucune autre action entre les deux
      if (!e.end || age < 1500 || (last && age < Math.min(60000, Math.max(4000, e.end - e.at)))) return e.p.then((r) => (r && typeof r === 'object' && r.code !== 'ask' ? { ...r, repeated: true, note: 'Même ordre reçu deux fois : exécuté une seule fois. again:true pour le répéter.' } : r));
    }
    const x = { at: now, end: 0, turn: ++this.turn }; x.p = Promise.resolve().then(fn).finally(() => { x.end = Date.now(); });
    this.m.set(key, x); if (this.m.size > 60) for (const [k, v] of this.m) if (v.end && now - v.end > 60000) this.m.delete(k);
    return x.p;
  }
}
module.exports = { Once };
