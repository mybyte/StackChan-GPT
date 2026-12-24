const fs = require('node:fs');
const path = require('node:path');
const root = path.join(__dirname, '..');
const target = path.join(root, 'assets');
function copy(source, dest) {
  const file = path.join(target, dest);
  fs.mkdirSync(path.dirname(file), {recursive: true});
  fs.copyFileSync(path.join(root, source), file);
}
copy('../app/assets/stack_chan_model.glb', 'robot.glb');
for (const name of ['three.core.js', 'three.module.js']) {
  copy('node_modules/three/build/' + name, 'three/' + name);
}
for (const name of ['loaders/GLTFLoader.js', 'utils/BufferGeometryUtils.js', 'utils/SkeletonUtils.js']) {
  copy('node_modules/three/examples/jsm/' + name, 'three/addons/' + name);
}
for (const name of ['inter', 'jetbrains-mono']) {
  copy(`node_modules/@fontsource-variable/${name}/files/${name}-latin-wght-normal.woff2`, name + '.woff2');
}
for (const name of ['@fontsource-variable/inter', '@fontsource-variable/jetbrains-mono', 'three', 'lucide-static']) {
  copy('node_modules/' + name + '/LICENSE', 'licenses/' + path.basename(name) + '.txt');
}
copy('../LICENSE', 'licenses/StackChan.txt');
copy('../NOTICE', 'licenses/NOTICE.txt');

const icons = `settings-2 settings mic mic-off camera camera-off video video-off wifi wifi-off
  volume-2 volume-x headphones monitor speaker pause play power rotate-ccw
  chevron-down check x plus minus focus box scan maximize expand shrink
  cpu clock-3 memory-stick hard-drive file-up folder-open folder
  circle-help circle-alert info radio mouse mouse-pointer-2 mouse-pointer-click
  hand move-3d arrow-up-right refresh-cw trash-2 rotate-3d ellipsis
  square circle-check triangle-alert aperture loader-circle ear`.split(/\s+/);
const symbols = icons.map(name => {
  const file = path.join(root, 'node_modules/lucide-static/icons', name + '.svg');
  const paths = fs.readFileSync(file, 'utf8').match(/<svg[^>]*>([\s\S]*)<\/svg>/)[1];
  return `<symbol id="${name}" viewBox="0 0 24 24">${paths}</symbol>`;
});
fs.writeFileSync(path.join(target, 'icons.svg'), `<svg xmlns="http://www.w3.org/2000/svg">${symbols.join('')}</svg>`);

// Render the same vector mark used by the app at native OS icon sizes.
const { Resvg } = require('@resvg/resvg-js');
const source = fs.readFileSync(path.join(root, 'ui/index.html'), 'utf8');
const mark = source.match(/<svg class="logo"[\s\S]*?<\/svg>/)[0]
  .replace('<svg ', '<svg xmlns="http://www.w3.org/2000/svg" ');
const sizes = [16, 32, 48, 64, 128, 256, 512, 1024];
const png = sizes.map(value => Buffer.from(new Resvg(mark, {fitTo:{mode:'width', value}}).render().asPng()));
fs.writeFileSync(path.join(target, 'icon.png'), png[5]);
const small = png.slice(0,6);
const ico = Buffer.alloc(6 + 16 * small.length);
ico.writeUInt16LE(1,2);
ico.writeUInt16LE(small.length,4);
let offset = ico.length;
small.forEach((bytes, i) => {
  const entry = 6 + 16 * i;
  ico[entry] = ico[entry + 1] = sizes[i] % 256;
  ico.writeUInt16LE(1, entry + 4);
  ico.writeUInt16LE(32, entry + 6);
  ico.writeUInt32LE(bytes.length, entry + 8);
  ico.writeUInt32LE(offset, entry + 12);
  offset += bytes.length;
});
fs.writeFileSync(path.join(target, 'icon.ico'), Buffer.concat([ico, ...small]));
function section(type, bytes) {
  const header = Buffer.alloc(8);
  header.write(type,0);
  header.writeUInt32BE(bytes.length + 8,4);
  return Buffer.concat([header,bytes]);
}
const mac = ['icp4','icp5',null,'icp6','ic07','ic08','ic09','ic10']
  .flatMap((key, index) => key ? [section(key,png[index])] : []);
fs.writeFileSync(path.join(target, 'icon.icns'), section('icns',Buffer.concat(mac)));
