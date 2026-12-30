// Fausse app de discussion pour les essais : même éditeur riche que Teams (CKEditor 5), noms inventés, aucun réseau.
const { app, BrowserWindow } = require('electron'); const fs = require('fs'), path = require('path'); const out = (process.argv.find((a) => a.startsWith('--banc=')) || '').slice(7);
app.setPath('userData', path.join(out, 'profil')); app.commandLine.appendSwitch('force-renderer-accessibility');
app.whenReady().then(() => {
  const w = new BrowserWindow({ width: 900, height: 620, x: 80, y: 80, title: 'Conversation | Microsoft Teams', show: false, webPreferences: { backgroundThrottling: false } }); w.showInactive(); w.loadFile(path.join(__dirname, 'discussion.html'));
  const f = path.join(out, 'etat.json'), c = path.join(out, 'ordre.js');
  setInterval(() => w.webContents.executeJavaScript('window.S?JSON.stringify(S()):""').then((s) => { if (s) { fs.writeFileSync(f + '.t', s); fs.renameSync(f + '.t', f); } }, () => {}), 60);
  setInterval(() => { try { const s = fs.readFileSync(c, 'utf8'); fs.unlinkSync(c); w.webContents.executeJavaScript(s).catch(() => {}); } catch {} }, 50);
});
app.on('window-all-closed', () => app.quit());
