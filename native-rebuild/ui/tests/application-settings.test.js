import test from 'node:test';
import assert from 'node:assert/strict';
import {existsSync,readFileSync} from 'node:fs';
import {spawnSync} from 'node:child_process';
import {fileURLToPath} from 'node:url';
import {homedir} from 'node:os';
import path from 'node:path';
const moduleUrl=new URL('../application-settings.js',import.meta.url);
test('独立设置模块验证固定快照，不接受旧更新协议或凭据',async()=>{
  assert.ok(existsSync(moduleUrl),'需要独立 application-settings.js');
  const {mountApplicationSettings,isApplicationSettingsSnapshot}=await import(moduleUrl);
  assert.equal(typeof mountApplicationSettings,'function');
  const message={version:1,type:'app-settings-state',revision:1,language:'zh-CN',uiTheme:'dark-violet',performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},autostart:false,
    busy:false,error:'',update:{status:'idle',version:'',progress:0}};
  assert.equal(isApplicationSettingsSnapshot(message),true);
  assert.equal(isApplicationSettingsSnapshot({...message,updateReminders:true}),true);
  assert.equal(isApplicationSettingsSnapshot({...message,updateReminders:false,interfaceScale:70}),true);
  assert.equal(isApplicationSettingsSnapshot({...message,updateReminders:'yes'}),false);
  for(const fields of [{language:'fr'},{uiTheme:'bright-red'},
    {performanceSettings:{...message.performanceSettings,algorithm:'unknown'}},{autostart:null},{busy:'true'},{revision:-1},
    {revision:Infinity},{error:'<script>'},{token:'secret'},{update:{status:'latest',version:'',progress:0}},
    {update:{status:'available',version:'2',progress:101}}])
    assert.equal(isApplicationSettingsSnapshot({...message,...fields}),false,JSON.stringify(fields));
  const css=readFileSync(new URL('../application-settings.css',import.meta.url),'utf8');
  const shared=readFileSync(new URL('../settings-frame.css',import.meta.url),'utf8');
  assert.match(shared,/\.settings--sidebar, \.application-settings\s*\{/);
  assert.doesNotMatch(css,/grid-template-columns:\s*(?:220|190)px/,'application settings reuse the shared responsive sidebar');
  assert.match(css,/width:\s*88px/);
  assert.equal(isApplicationSettingsSnapshot({...message,uiTheme:'light-blue'}),true,'旧云白快照的其他设置仍可读取');
  assert.equal(isApplicationSettingsSnapshot({...message,launchpadHotkey:'Alt+Space',clipboardHotkey:'Ctrl+Shift+V',screenshotHotkey:'Alt+A'}),true,'全局快捷键可选字段兼容');
  assert.equal(isApplicationSettingsSnapshot({...message,launchpadHotkey:''}),true,'空字符串表示禁用该全局快捷键');
  assert.equal(isApplicationSettingsSnapshot({...message,launchpadHotkey:'Space'}),false,'缺少修饰键的全局快捷键必须拒绝');
  assert.equal(isApplicationSettingsSnapshot({...message,backupStatus:'exported',backupFileCount:12}),true,'配置备份状态字段兼容');
  assert.match(await readFileSync(new URL('../application-settings.js',import.meta.url),'utf8'),/data-setting="autostart"/);
  assert.match(await readFileSync(new URL('../application-settings.js',import.meta.url),'utf8'),/data-settings-section/);
  assert.match(await readFileSync(new URL('../application-settings.js',import.meta.url),'utf8'),/exportConfigBackup/);
  const {validApplicationSettingsCommand}=await import('../settings-account-protocol.js');
  assert.equal(validApplicationSettingsCommand('launchpadHotkey',{value:'Alt+Space'}),true);
  assert.equal(validApplicationSettingsCommand('triggerScreenshot',{}),false);
  for(const key of ['clipboardHotkey','screenshotHotkey'])
    assert.equal(validApplicationSettingsCommand(key,{value:'Alt+A'}),false);
  assert.doesNotMatch(readFileSync(moduleUrl,'utf8'),/data-interface-scale-control|application-interface-scale|screenshotHotkey|clipboardHotkey/);
  assert.doesNotMatch(await readFileSync(new URL('../application-settings.js',import.meta.url),'utf8'),/data-support-note/);
});
test('设置 DOM 的 pending、语言、返回与更新兼容性回归',t=>{
  const jsdom=process.env.LUME_JSDOM_PATH || process.env.LUME_JSDOM;
  if(!jsdom) return t.skip('设置 LUME_JSDOM_PATH 为已有 jsdom/lib/api.js 绝对路径后运行 DOM 回归');
  assert.ok(existsSync(moduleUrl),'需要独立 application-settings.js');
  const result=spawnSync(process.execPath,[fileURLToPath(new URL('./application-settings-dom.mjs',import.meta.url)),jsdom],{encoding:'utf8'});
  assert.equal(result.status,0,result.stdout+result.stderr);
  t.diagnostic(result.stdout.trim());
});
test('真实浏览器验证标题栏鼠标退出、头像回退及五种尺寸设置页面',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',
},()=>{
  const playwright=process.env.LUME_PLAYWRIGHT_DIR ||
    path.join(homedir(),'.cache/codex-runtimes/codex-primary-runtime/dependencies/node/node_modules/playwright');
  const output=fileURLToPath(new URL('../../../build-artifacts/native-rebuild/application-settings-browser/',import.meta.url));
  const result=spawnSync(process.execPath,[
    fileURLToPath(new URL('./application-settings-browser.mjs',import.meta.url)),playwright,output,
  ],{encoding:'utf8',timeout:120000});
  assert.equal(result.status,0,result.stdout+result.stderr);
});
