'use strict';
// Réglages par défaut et passage des versions précédentes. Aucun garde-fou n'est levé en silence.
const DEFAULTS = { relayUrl: '', muse: 0, autostart: true, startMinimized: true, tokenEncrypted: '', mode: 'demander', flash: true, overlay: true, web: false, seen: '' };
function migrate(saved) {
  const s = { ...saved };
  // Versions 3 : « complet » + case « Me demander avant une action risquée »
  if (s.mode === 'complet') s.mode = s.askRisky === false ? 'tout' : 'demander';
  if (!['tout', 'demander', 'liste'].includes(s.mode)) s.mode = DEFAULTS.mode;
  delete s.askRisky; return { ...DEFAULTS, ...s };
}
module.exports = { DEFAULTS, migrate };
