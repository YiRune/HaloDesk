import test from 'node:test';
import assert from 'node:assert/strict';
import {readFile} from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness,dismissReleaseGuide} from './component-settings-browser.mjs';

function fixture(){
  const listeners=new Set(),commands=[];
  const catalog=Array.from({length:15},(_,i)=>({id:`warm-${i}`,title:`Wallpaper ${i}`,kind:'video',
    url:`https://static.lumedesktop.com/warm-${i}.mp4`,
    thumbnail:`https://static.lumedesktop.com/thumbnails/warm-${i}.jpg`,
    heroThumbnail:`https://static.lumedesktop.com/hero-thumbnails/warm-${i}.jpg`,
    width:1920,height:1080,bytes:1000,libraryId:''}));
  if(!sessionStorage.getItem('warm-fixture-started')){
    localStorage.setItem('lume.home.hero',JSON.stringify({...catalog[3],source:catalog[3].heroThumbnail,url:catalog[3].heroThumbnail}));
    sessionStorage.setItem('warm-fixture-started','1');
  }
  let current={version:1,type:'wallpaper-state',revision:0,status:'idle',error:'',loadStatus:'loaded',
    playerAvailable:true,catalogStatus:'loading',catalogError:'',catalog:[],library:[],displays:[],likedIds:[],
    download:{id:'',status:'idle',received:0,total:0,error:''},pauseFullscreen:false};
  const emit=message=>listeners.forEach(listener=>listener({data:message}));
  window.homeFixture={commands,
    catalog(){current={...current,revision:current.revision+1,catalogStatus:'ready',catalog:structuredClone(catalog)};emit(current);},
    snapshot(){current={...structuredClone(current),revision:current.revision+1};emit(current);},
    visibility(visible,generation){emit({version:1,type:'visibility',visible,generation});},
  };
  window.chrome={webview:{
    addEventListener(name,listener){if(name==='message')listeners.add(listener);},
    removeEventListener(name,listener){if(name==='message')listeners.delete(listener);},
    postMessage(command){commands.push(command);if(command==='v1|ready')queueMicrotask(()=>{
      emit({version:1,type:'app-settings-state',revision:1,language:'zh-CN',performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},autostart:false,
        busy:false,error:'',update:{status:'idle',version:'',progress:0}});emit(current);
    });},
  }};
}

test('overview keeps the settings shell and ignores retired wallpaper data without loading remote covers',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:45000,
},async()=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/page-warmup-dock-20261105/home-browser',import.meta.url));
  const harness=await createBrowserHarness(output);
  const context=await harness.browser.newContext({viewport:{width:1536,height:864},reducedMotion:'reduce'});
  const page=await context.newPage();page.setDefaultTimeout(8000);
  const errors=[],requests=[];page.on('pageerror',error=>errors.push(error.message));
  const cover=await readFile(new URL('../assets/black-texture.webp',import.meta.url));
  await page.route('https://static.lumedesktop.com/**',async route=>{
    requests.push(route.request().url());await route.fulfill({status:200,contentType:'image/webp',body:cover});
  });
  try{
    await page.addInitScript(fixture);await page.goto(harness.origin);
    await dismissReleaseGuide(page);
    const overview=page.locator('.hd-status-strip');
    await overview.waitFor();
    assert.equal(await page.locator('.hd-grid--modules [role="switch"]').count(),4);
    assert.equal(await page.locator('.hd-grid:not(.hd-grid--modules) [role="switch"]').count(),8);
    await page.evaluate(()=>{
      window.initialShell=document.querySelector('.hd-shell');
      window.initialSearch=document.querySelector('.SearchInput');
      window.initialOverview=document.querySelector('.hd-status-strip');
      homeFixture.catalog();
      for(let i=0;i<4;i++)homeFixture.snapshot();
    });
    assert.ok(await page.evaluate(()=>window.initialOverview===document.querySelector('.hd-status-strip')));
    await page.locator('.hd-nav [data-view="widgets"]').click();
    assert.equal(await page.locator('.hd-card [role="switch"]').count(),13);
    await page.locator('.hd-nav [data-workspace="overview"]').click();
    await overview.waitFor();
    assert.ok(await page.evaluate(()=>window.initialShell===document.querySelector('.hd-shell')&&
      window.initialSearch===document.querySelector('.SearchInput')));
    await page.evaluate(()=>window.homeFixture.visibility(false,1));
    await page.waitForTimeout(150);
    await page.evaluate(()=>window.homeFixture.visibility(true,2));
    await page.waitForTimeout(150);
    await page.reload();
    await overview.waitFor();
    await page.evaluate(()=>window.homeFixture.catalog());
    assert.equal(await page.locator('.HomeHero,[data-wallpaper-id]').count(),0);
    assert.deepEqual(requests,[],'no cover or video requests from retired home state');
    assert.deepEqual(errors,[]);
  }finally{await context.close();await harness.close();}
});
