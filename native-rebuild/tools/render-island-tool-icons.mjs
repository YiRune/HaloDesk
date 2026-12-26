import {createRequire} from 'node:module';
import {fileURLToPath} from 'node:url';
import path from 'node:path';

// LUME_SHARP_MODULE can point to an installed or bundled sharp module.
const sharp=createRequire(import.meta.url)(process.env.LUME_SHARP_MODULE||'sharp');
const assets=fileURLToPath(new URL('../platform/windows/dynamic_island/assets/',import.meta.url));
await sharp(path.join(assets,'lume-mark-white.svg'),{density:768})
  .resize(256,256,{fit:'contain',background:'#00000000'}).png()
  .toFile(path.join(assets,'lume-mark-white.png'));
console.log('Rendered the Lume mark.');
