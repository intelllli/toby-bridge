// À lancer sur un vrai Windows ou un vrai Mac : autotest complet, puis Bloc-notes sous Windows.
const { Engine } = require('../src/agent/engine'); const { Shell } = require('../src/agent/shell'); const { runSelfTest } = require('../src/agent/selftest'); const path = require('node:path');
process.env.TOBY_TRACE = '1';
(async () => {
  const mac = process.platform === 'darwin', exe = path.join(__dirname, '../resources', mac ? 'toby-engine-mac' : 'toby-engine.exe'), engine = new (mac ? require('../src/agent/engine-mac').MacEngine : Engine)(exe, { launcher: process.env.WINE }), shell = new Shell(); engine.on('trace', (t) => /garde/.test(t.m) && console.log('      ', t.t, t.m)); await engine.start();
  const r = await runSelfTest({ engine, exe, shell, onStep: (s) => s.state !== 'run' && console.log(s.ok ? 'OK ' : 'KO ', s.name, s.ms + ' ms', s.note) }); let ok = r.ok;
  if (process.platform === 'win32') {
    const o = await engine.call('launch', { app: 'notepad.exe', newWindow: true }), w = o.window?.id; console.log('Bloc-notes', JSON.stringify(o));
    const s = await engine.call('set', { window: w, text: 'Écrit par Toby, en arrière-plan', timeout: 5000 }); console.log('écriture', JSON.stringify(s)); ok &&= s.ok;
    console.log('apps installées', (await engine.call('apps')).count);
  }
  shell.close(); engine.stop(); process.exit(ok ? 0 : 1);
})();
