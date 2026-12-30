// Fabrique les apps Mac depuis Linux (sur un Mac : npm run dist:mac). Signature locale « ad hoc », sans compte Apple.
const { packager } = require('@electron/packager'); const fs = require('node:fs'); const path = require('node:path'); const { execFileSync } = require('node:child_process');
const root = path.join(__dirname, '..'), out = path.join(root, 'dist-mac'), pkg = require('../package.json'), stage = path.join(out, 'stage');
(async () => {
  fs.rmSync(out, { recursive: true, force: true }); fs.mkdirSync(path.join(stage, 'relay/src'), { recursive: true });
  fs.cpSync(path.join(root, 'src'), path.join(stage, 'src'), { recursive: true }); fs.copyFileSync(path.join(root, 'relay/src/index.js'), path.join(stage, 'relay/src/index.js'));
  fs.writeFileSync(path.join(stage, 'package.json'), JSON.stringify({ name: pkg.name, version: pkg.version, main: pkg.main, description: pkg.description, author: pkg.author }));
  for (const [arch, bin] of [['x64', 'x86_64'], ['arm64', 'aarch64']].filter(([a]) => !process.env.SEUL || process.env.SEUL === a)) {
    const eng = path.join(out, 'toby-engine-mac'); fs.copyFileSync(path.join(root, 'resources/toby-engine-mac-' + bin), eng); fs.chmodSync(eng, 0o755);
    const [dir] = await packager({ dir: stage, out, name: 'Toby Bridge', platform: 'darwin', arch, electronVersion: pkg.devDependencies.electron, asar: true, overwrite: true, prune: false, quiet: true, appBundleId: pkg.build.appId, appVersion: pkg.version, icon: path.join(__dirname, 'icon.icns'), extraResource: [eng], extendInfo: { LSUIElement: true, LSMinimumSystemVersion: '12.0' }, appCategoryType: 'public.app-category.productivity' });
    const appDir = path.join(dir, 'Toby Bridge.app'); execFileSync(process.env.RCODESIGN || 'rcodesign', ['sign', appDir], { stdio: ['ignore', 'ignore', 'inherit'] });
    const zip = path.join(out, `Toby-Bridge-${pkg.version}-mac-${arch}.zip`); execFileSync('zip', ['-qry', zip, 'Toby Bridge.app'], { cwd: dir }); console.log(zip);
  }
})().catch((e) => { console.error(e); process.exit(1); });
