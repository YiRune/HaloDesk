import test from 'node:test';
import assert from 'node:assert/strict';
import {spawnSync} from 'node:child_process';
import {createHash} from 'node:crypto';
import {mkdir,mkdtemp,readFile,writeFile,access} from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';

const repo=fileURLToPath(new URL('../../../',import.meta.url));
const stageScript=path.join(repo,'native-rebuild/cmake/StageUi.cmake');
const realUiSource=path.join(repo,'native-rebuild/ui');
const cssPartials=[
  'halodesk-ui-shell.css',
  'halodesk-ui-settings.css',
  'halodesk-ui-components.css',
  'halodesk-ui-updates.css',
];

function runStage(source,destination,header) {
  return spawnSync(process.env.CMAKE||'cmake',[
    `-DUI_SOURCE=${source}`,`-DUI_DESTINATION=${destination}`,`-DUI_INTEGRITY_HEADER=${header}`,'-P',stageScript,
  ],{encoding:'utf8',windowsHide:true});
}

test('UI staging excludes browser evidence and removes artifacts from incremental output',async t=>{
  const artifacts=path.join(repo,'build-artifacts/ui-staging-tests');
  await mkdir(artifacts,{recursive:true});
  const root=await mkdtemp(path.join(artifacts,'case-'));
  const source=path.join(root,'source'),destination=path.join(root,'staged');
  const header=path.join(root,'generated/ui_integrity_manifest.h');
  const put=async(base,relative,text='fixture')=>{
    const file=path.join(base,relative);await mkdir(path.dirname(file),{recursive:true});await writeFile(file,text);
  };
  const run=()=>{
    const result=runStage(source,destination,header);
    assert.equal(result.status,0,result.error?.message||result.stderr||result.stdout);
  };
  const included=['index.html','app.js','assets/icons/example.png','assets/sources/example.md',
    'assets/weather/locations.json','vendor/opencc-js.js'];
  const excluded=['build-artifacts/screenshots/new.png','test-results/example.png','playwright-report/report.html',
    'coverage/report.js','.cache/example.png','tests/fixture.js','tools/probe.js','node_modules/example/index.js',
    'music-visualizers/reference/verification/frame.png','music-effects/rain/evidence/frame.png'];
  for(const relative of [...included,...excluded])await put(source,relative);
  run();
  const manifest=await readFile(path.join(destination,'payload-manifest.txt'),'utf8');
  const integrity=await readFile(header,'utf8');
  assert.deepEqual(manifest.trim().split(/\r?\n/).sort(),[...included].sort());
  for(const relative of included)assert.equal(await readFile(path.join(destination,relative),'utf8'),'fixture');
  for(const relative of excluded){
    await assert.rejects(access(path.join(destination,relative)),{code:'ENOENT'});
    assert.ok(!integrity.includes(relative),'compiled integrity manifest excludes development files');
  }
  const stale=['build-artifacts/old-browser/frame.png','music-visualizers/reference/verification/stale.png'];
  for(const relative of stale)await put(destination,relative,'stale evidence');
  await put(source,'build-artifacts/new-browser/extra.png');
  run();
  for(const relative of stale)await assert.rejects(access(path.join(destination,relative)),{code:'ENOENT'});
  assert.equal(await readFile(path.join(destination,'payload-manifest.txt'),'utf8'),manifest);
  assert.equal(await readFile(header,'utf8'),integrity,'new test evidence cannot change the product identity');
  t.diagnostic(`UI staging fixture: ${root}`);
});

test('UI staging concatenates real halodesk-ui.css partials byte-identically and cleans stale partials',async t=>{
  const artifacts=path.join(repo,'build-artifacts/ui-staging-tests');
  await mkdir(artifacts,{recursive:true});
  const root=await mkdtemp(path.join(artifacts,'real-css-'));
  const destination=path.join(root,'staged');
  const header=path.join(root,'generated/ui_integrity_manifest.h');
  const partialBuffers=await Promise.all(cssPartials.map(name=>readFile(path.join(realUiSource,name))));
  const expectedCss=Buffer.concat(partialBuffers);
  const expectedSha=createHash('sha256').update(expectedCss).digest('hex');

  const first=runStage(realUiSource,destination,header);
  assert.equal(first.status,0,first.error?.message||first.stderr||first.stdout);
  const stagedCss=await readFile(path.join(destination,'halodesk-ui.css'));
  assert.ok(stagedCss.equals(expectedCss),'staged halodesk-ui.css must match Buffer.concat of 4 partials');

  const manifestEntries=(await readFile(path.join(destination,'payload-manifest.txt'),'utf8'))
    .trim().split(/\r?\n/);
  assert.equal(manifestEntries.filter(entry=>entry==='halodesk-ui.css').length,1);
  for(const partial of cssPartials){
    assert.ok(!manifestEntries.includes(partial),`manifest must omit ${partial}`);
    await assert.rejects(access(path.join(destination,partial)),{code:'ENOENT'});
  }
  const integrity=await readFile(header,'utf8');
  assert.ok(integrity.includes(`{L"halodesk-ui.css", ${expectedCss.length}ULL, "${expectedSha}"}`),
    'integrity header must record concatenated size and SHA-256');

  for(const partial of cssPartials)await writeFile(path.join(destination,partial),'stale partial');
  const second=runStage(realUiSource,destination,header);
  assert.equal(second.status,0,second.error?.message||second.stderr||second.stdout);
  for(const partial of cssPartials)await assert.rejects(access(path.join(destination,partial)),{code:'ENOENT'});
  assert.equal(await readFile(header,'utf8'),integrity,'re-staging after removing stale partials keeps identity');
  t.diagnostic(`real UI staging fixture: ${root} (entries=${manifestEntries.length})`);
});

test('UI staging fails on missing partial or altered halodesk-ui.css import order',async()=>{
  const artifacts=path.join(repo,'build-artifacts/ui-staging-tests');
  await mkdir(artifacts,{recursive:true});
  const root=await mkdtemp(path.join(artifacts,'bad-css-'));
  const put=async(base,relative,text)=>{
    const file=path.join(base,relative);await mkdir(path.dirname(file),{recursive:true});await writeFile(file,text);
  };
  const validEntry=cssPartials.map(name=>`@import "./${name}";`).join('\n')+'\n';

  const missingSrc=path.join(root,'missing-source');
  await put(missingSrc,'halodesk-ui.css',validEntry);
  for(const partial of cssPartials.slice(0,3))await put(missingSrc,partial,'/* partial */\n');
  const missingResult=runStage(missingSrc,path.join(root,'missing-dst'),path.join(root,'missing.h'));
  assert.notEqual(missingResult.status,0,'missing partial must fail staging');

  const orderSrc=path.join(root,'order-source');
  const swapped=[cssPartials[1],cssPartials[0],cssPartials[2],cssPartials[3]]
    .map(name=>`@import "./${name}";`).join('\n')+'\n';
  await put(orderSrc,'halodesk-ui.css',swapped);
  for(const partial of cssPartials)await put(orderSrc,partial,'/* partial */\n');
  const orderResult=runStage(orderSrc,path.join(root,'order-dst'),path.join(root,'order.h'));
  assert.notEqual(orderResult.status,0,'altered import order must fail staging');
});
