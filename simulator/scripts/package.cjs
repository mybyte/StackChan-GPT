const fs = require('node:fs/promises');
const path = require('node:path');
const pkg = require('../package.json');

async function build() {
  const { packager } = await import('@electron/packager');
  const root = path.join(__dirname, '..');
  const out = path.join(root, 'dist');
  const platform = process.argv[2] || process.platform;
  const arch = process.argv[3] || process.arch;
  if (!['darwin','win32','linux'].includes(platform) || !['x64','arm64'].includes(arch)) throw Error();
  const inputs = [
    'main.cjs', 'preload.cjs', 'host-network.cjs', 'portal.cjs', 'ui', 'assets', 'emu', 'scripts/smoke.cjs'
  ];
  await fs.mkdir(out, { recursive:true });
  const dir = await fs.mkdtemp(path.join(out,'stage-'));
  try {
    for (const file of inputs) {
      await fs.cp(path.join(root,file),path.join(dir,file), {
        recursive:true, filter: source => !/\.env|\.private/i.test(path.basename(source))
      });
    }
    const {name,productName,version,description,license,main,type} = pkg;
    await fs.writeFile(path.join(dir,'package.json'),JSON.stringify({
      name,productName,version,description,license,main,type
    }));
    const folders = await packager({
      name:productName, appVersion:version, appBundleId:'dev.stackchan.simulator',
      dir, platform, arch, out, icon:path.join(root,'assets/icon'),
      overwrite:true, asar:true, prune:false, quiet:true,
      electronVersion:pkg.devDependencies.electron,
      win32metadata:{CompanyName:'StackChan-GPT Contributors'},
      extendInfo:{
        NSCameraUsageDescription:'Nur bei aktivierter Webcam werden Bilder an den virtuellen StackChan übergeben.',
        NSMicrophoneUsageDescription:'Nur bei aktiviertem Mikrofon wird Ton an den virtuellen StackChan übergeben.'
      }
    });
    if (folders.length !== 1) throw Error();
    console.log('StackChan Simulator (' + platform + ', ' + arch + ') liegt im Ordner dist.');
  } finally {
    await fs.rm(dir, {recursive:true, force:true});
  }
}
build().catch(error => {
  const reason = ['EBUSY','EACCES','EINVAL','ENOENT','EPERM','ECONNRESET','EEXIST','ENOSPC','ERR_MODULE_NOT_FOUND']
    .find(code => code === error.code);
  if (reason) console.error(reason);
  const step = ['resedit', 'icon', 'archive', 'download', 'extract', 'checksum', 'asar', 'spawn', 'package.json']
    .find(label => String(error.stack).toLowerCase().includes(label));
  if (step) console.error('Fehler bei ' + step);
  console.error('Paket konnte nicht erstellt werden. Zielplattform, Architektur und Electron-Download prüfen.');
  process.exitCode = 1;
});
