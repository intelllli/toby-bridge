'use strict';
const fs = require('node:fs/promises');
const path = require('node:path');
const { expand } = require('./policy');

async function listDir({ path: p, limit = 300 }) {
  const dir = expand(p); const items = await fs.readdir(dir, { withFileTypes: true });
  const out = await Promise.all(items.slice(0, limit).map(async (d) => {
    const o = { name: d.name + (d.isDirectory() ? '/' : '') };
    if (d.isFile()) try { const s = await fs.stat(path.join(dir, d.name)); o.size = s.size; o.modified = s.mtime.toISOString().slice(0, 16); } catch {}
    return o;
  }));
  return { ok: true, path: dir, items: out, ...(items.length > limit ? { more: items.length - limit } : {}) };
}
async function readFile({ path: p, offset = 0, max = 60000 }) {
  const f = expand(p); const h = await fs.open(f, 'r');
  try {
    const { size } = await h.stat(); const b = Buffer.alloc(Math.min(Math.max(1, max), 400000, Math.max(0, size - offset)));
    const { bytesRead } = await h.read(b, 0, b.length, offset); const d = b.subarray(0, bytesRead);
    if (d.subarray(0, 4000).includes(0) && !(d[0] === 0xff && d[1] === 0xfe)) return { ok: true, path: f, size, binary: true, note: 'Fichier binaire, contenu non renvoyé.' };
    const text = d[0] === 0xff && d[1] === 0xfe ? d.subarray(2).toString('utf16le') : d.toString('utf8').replace(/^\uFEFF/, '');
    return { ok: true, path: f, size, text, ...(offset + bytesRead < size ? { nextOffset: offset + bytesRead } : {}) };
  } finally { await h.close(); }
}
async function writeFile({ path: p, text = '', append }) {
  const f = expand(p); await fs.mkdir(path.dirname(f), { recursive: true });
  let backup;
  if (append) await fs.appendFile(f, text, 'utf8');
  else {
    // Jamais d'écrasement sans filet : la version précédente reste à côté
    try { await fs.access(f); backup = f + '.toby-bak'; await fs.copyFile(f, backup); } catch { backup = undefined; }
    const tmp = f + '.toby-tmp'; await fs.writeFile(tmp, text, 'utf8'); await fs.rename(tmp, f);
  }
  return { ok: true, path: f, bytes: Buffer.byteLength(text), ...(backup ? { backup } : {}) };
}
async function findFiles({ path: p, name, limit = 100 }) {
  const root = expand(p); const end = Date.now() + 8000; const out = []; const q = [root];
  const n = (s) => s.normalize('NFD').replace(/[\u0300-\u036f]/g, '').toLowerCase(); const want = n(String(name || ''));
  const re = /[*?]/.test(want) ? new RegExp('^' + want.replace(/[.+^${}()|[\]\\]/g, '\\$&').replace(/\*/g, '.*').replace(/\?/g, '.') + '$') : null;
  while (q.length && out.length < limit && Date.now() < end) {
    const dirs = q.splice(0, 24);
    await Promise.all(dirs.map(async (d) => {
      let it; try { it = await fs.readdir(d, { withFileTypes: true }); } catch { return; }
      for (const e of it) {
        if (out.length < limit && (re ? re.test(n(e.name)) : n(e.name).includes(want))) out.push(path.join(d, e.name) + (e.isDirectory() ? path.sep : ''));
        if (e.isDirectory() && !e.isSymbolicLink() && !/^(node_modules|\.git|AppData|\$Recycle\.Bin|Windows)$/i.test(e.name)) q.push(path.join(d, e.name));
      }
    }));
  }
  return { ok: true, files: out, complete: !q.length };
}
module.exports = { listDir, readFile, writeFile, findFiles };
