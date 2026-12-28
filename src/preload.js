const { contextBridge, ipcRenderer } = require('electron');
const CALLS = ['state', 'save', 'token:copy', 'token:regen', 'pause', 'selftest', 'browser:show', 'log:open', 'win', 'confirm:info', 'confirm:reply', 'nav', 'menu', 'overlay:ready', 'relay:url', 'log:list', 'log:clear', 'wizard', 'open', 'relay:create', 'muse:copy', 'perm'];
const EVENTS = ['state', 'log', 'cursor', 'nav', 'selftest', 'menu', 'relay-step'];
contextBridge.exposeInMainWorld('toby', {
  call: (name, ...a) => { if (!CALLS.includes(name)) throw new Error('refusé'); return ipcRenderer.invoke(name, ...a); },
  on: (name, cb) => { if (EVENTS.includes(name)) ipcRenderer.on(name, (_e, d) => cb(d)); }
});
