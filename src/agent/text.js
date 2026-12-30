'use strict';
// Comparer des noms et des textes comme une personne le ferait : casse, accents, ponctuation et émojis ne comptent pas.
const norm = (s) => String(s ?? '').normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase().replace(/[\u2018\u2019]/g, "'").replace(/\s+/g, ' ').trim();
const toks = (s) => norm(s).split(/[^\p{L}\p{N}]+/u).filter(Boolean);
const bare = (s) => toks(s).join('') || norm(s).replace(/[\s\u200b\u200d\ufe0f]/g, '');
const short = (s, n = 90) => { s = String(s ?? '').replace(/\s+/g, ' ').trim(); return s.length > n ? s.slice(0, n) + '…' : s; };
const sleep = (ms) => new Promise((r) => setTimeout(r, ms));
// Ce que les apps ajoutent devant un nom : « Conversation de groupe … », « Non lu … »
const HEAD = /^(?:(?:le|la|les|l'|du|des|the|mon|ma|notre|my|our|conversation|discussion|chat|groupe?|canal|channel|messages?|non lus?|unread|epinglee?s?|pinned|favoris?|de|avec|with|nouveaux?|new|en ligne|disponible|available|absente?|away|occupee?|busy|hors ligne|offline)\b[\s,:.]*)+/;
// 100 : même nom ; 90 : commence par ; 70 : tous les mots, au début ; 40 : débuts de mots ; 0 : rien à voir
function rank(name, want) {
  let best = 0; const strip = (s) => norm(s).replace(HEAD, '');
  for (const w of new Set([want, strip(want)])) {
    const W = toks(w); if (!W.length) { if (w && bare(w) && bare(name) === bare(w)) best = 100; continue; }
    for (const n of new Set([name, strip(name)])) {
      const N = toks(n); if (!N.length) continue; const head = N.slice(0, W.length + 2);
      const s = W.every((x, i) => N[i] === x) ? (N.length === W.length ? 100 : 90) : W.every((x) => head.includes(x)) ? (N.length === W.length ? 95 : 70) : W.every((x) => head.some((y) => y.startsWith(x))) ? 40 : 0;
      best = Math.max(best, s);
    }
  }
  return best;
}
module.exports = { norm, toks, bare, short, sleep, rank };
