import test from 'node:test';
import assert from 'node:assert/strict';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness,dismissReleaseGuide} from './component-settings-browser.mjs';

test('Dock layout controls work through the real page and native protocol',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',timeout:90000,
},async()=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/native-rebuild/browser/dock-layout/',import.meta.url));
  const harness=await createBrowserHarness(output);
  try {
    for(const language of ['zh-CN','en'])for(const width of [1536,680]) {
      const page=await harness.browser.newPage({viewport:{width,height:1000}});
      try {
        await page.addInitScript(({language})=>{
          const listeners=new Set();
          const state={version:1,type:'dock-state',enabled:true,running:true,material:'liquid-glass',
            reflection:false,systemTray:false,iconScale:100,position:50,positionMode:'center',positionOffset:0,bottomOffset:0,iconSpacing:10,pinned:11,added:0,
            launchpadScale:100,launchpadIconScale:100,
            materialStatus:'native-ready',loadStatus:'loaded',error:'',result:'snapshot',saved:false};
          const emit=data=>listeners.forEach(listener=>listener({data}));
          window.dockFixture={commands:[],state,delay:0,fail:false};
          window.chrome={webview:{addEventListener:(_,listener)=>listeners.add(listener),
            removeEventListener:(_,listener)=>listeners.delete(listener),postMessage(command){
              window.dockFixture.commands.push(command);
              if(command==='v1|ready')queueMicrotask(()=>{
                emit({version:1,type:'app-settings-state',revision:1,language,performanceSettings:{fullscreenBehavior:'pause',focusBehavior:'ignore',batteryBehavior:'ignore',powerSaverBehavior:'ignore',remoteDesktopBehavior:'pause',restartAfterLockScreen:false,displayPausePolicy:'per-display',algorithm:'grid'},autostart:false,
                  busy:false,error:'',update:{status:'idle',version:'',progress:0}});
                emit({...state});emit({version:1,type:'navigate',page:'dock'});
              });
              if(typeof command==='string'&&command.startsWith('v1|dock|'))setTimeout(()=>{
                const [, ,key,value]=command.split('|');
                if(window.dockFixture.fail){emit({...state,error:'save',result:'applied',saved:false});return;}
                if(key==='reset')Object.assign(state,{iconScale:100,position:50,bottomOffset:0,iconSpacing:10,launchpadScale:100,launchpadIconScale:100});
                else if(['iconScale','position','bottomOffset','iconSpacing','launchpadScale','launchpadIconScale'].includes(key))state[key]=Number(value);
                else if(key==='positionOffset')state[key]=Number(value);
                else if(key==='positionMode')state[key]=value;
                else if(['reflection','systemTray'].includes(key))state[key]=value==='true';
                emit({...state,result:'applied',saved:true});
              },window.dockFixture.delay);
            }}};
        },{language});
        await page.goto(harness.origin);await dismissReleaseGuide(page);
        await page.locator('#dock-bottom-offset').waitFor();
        const panel=page.locator('[data-settings-scope="dock"]');
        assert.equal(await panel.locator('[data-tab]').count(),0,'Dock uses one settings page');
        const beforeNavigation=await page.evaluate(()=>({state:structuredClone(dockFixture.state),
          writes:dockFixture.commands.filter(command=>typeof command==='string'&&command.startsWith('v1|dock|'))}));
        const info=panel.locator('[data-action="toggle-settings-info"]');
        await info.click();
        assert.ok(await panel.locator('[data-settings-info]').isVisible());
        await info.click();
        assert.equal(await panel.locator('[data-dock-material]').count(),4);
        for(const action of ['dock-reflection','dock-reset'])
          assert.equal(await page.locator('[data-action="'+action+'"]').count(),1);
        await page.screenshot({path:path.join(harness.output,`dock-${language}-${width}-settings.png`),fullPage:true});
        assert.deepEqual(await page.evaluate(()=>({state:structuredClone(dockFixture.state),
          writes:dockFixture.commands.filter(command=>typeof command==='string'&&command.startsWith('v1|dock|'))})),beforeNavigation,
          'opening the help text does not save or alter Dock settings');
        for(const [id,value,field] of [['dock-icon-scale','105','iconScale'],['dock-bottom-offset','80','bottomOffset'],['dock-icon-spacing','24','iconSpacing'],['dock-launchpad-scale','83','launchpadScale'],['dock-launchpad-icon-scale','50','launchpadIconScale']]) {
          await page.locator(`#${id}`).evaluate((input,value)=>{
            input.value=value;
            input.dispatchEvent(new Event('input',{bubbles:true}));
            input.dispatchEvent(new Event('change',{bubbles:true}));
          },value);
          await page.waitForFunction(([field,value])=>window.dockFixture.state[field]===Number(value),[field,value]);
          assert.ok(await page.evaluate(command=>window.dockFixture.commands.includes(command),`v1|dock|${field}|${value}`));
          assert.equal(await page.locator(`#${id}-number`).inputValue(),value,'slider syncs numeric input');
        }
        await page.locator('[data-dock-position="left"]').click();
        await page.waitForFunction(()=>window.dockFixture.state.positionMode==='left');
        assert.ok(await page.locator('[data-dock-position-offset-row]').isVisible());
        const offset=page.locator('#dock-position-offset-number');
        await offset.fill('25');await offset.press('Enter');
        await page.waitForFunction(()=>window.dockFixture.state.positionOffset===25);
        assert.ok(await page.evaluate(()=>window.dockFixture.commands.includes('v1|dock|positionOffset|25')));
        await page.locator('[data-dock-position="right"]').click();
        await page.waitForFunction(()=>window.dockFixture.state.positionMode==='right');
        await page.locator('[data-dock-position="center"]').click();
        await page.waitForFunction(()=>window.dockFixture.state.positionMode==='center');
        assert.ok(await page.locator('[data-dock-position-offset-row]').isHidden());
        for(const [id,value,key] of [['dock-icon-scale','81','iconScale'],['dock-bottom-offset','73','bottomOffset'],['dock-icon-spacing','17','iconSpacing'],['dock-launchpad-scale','97','launchpadScale'],['dock-launchpad-icon-scale','120','launchpadIconScale']]){
          const field=page.locator(`#${id}-number`);await field.fill(value);
          assert.equal(await page.locator(`#${id}`).inputValue(),value,'typing previews slider');
          await field.press('Enter');
          await page.waitForFunction(([key,value])=>window.dockFixture.state[key]===Number(value),[key,value]);
          assert.equal(await field.inputValue(),value);
        }
        const numeric=page.locator('#dock-launchpad-icon-scale-number');
        for(const invalid of ['','49','121','75.5']){
          await numeric.fill(invalid);await numeric.press('Enter');
          assert.equal(await numeric.inputValue(),'120','invalid input restores confirmed value');
          assert.equal(await page.evaluate(()=>window.dockFixture.state.launchpadIconScale),120);
        }
        await numeric.fill('50');await numeric.press('Tab');
        await page.waitForFunction(()=>window.dockFixture.state.launchpadIconScale===50);
        await numeric.fill('88');await numeric.press('Escape');
        assert.equal(await numeric.inputValue(),'50','Escape cancels draft');
        assert.equal(await page.evaluate(()=>window.dockFixture.state.launchpadIconScale),50);
        await page.evaluate(()=>{window.dockFixture.delay=150;window.dockFixture.fail=true;});
        await numeric.fill('81');await numeric.press('Enter');
        assert.equal(await numeric.inputValue(),'81','submitted draft remains until native acknowledgement');
        await page.waitForFunction(()=>document.querySelector('#dock-launchpad-icon-scale-number').value==='50');
        assert.equal(await page.locator('#dock-launchpad-icon-scale').inputValue(),'50','failed save restores slider too');
        assert.equal(await page.evaluate(()=>window.dockFixture.state.launchpadIconScale),50);
        await page.evaluate(()=>{window.dockFixture.delay=0;window.dockFixture.fail=false;});
        const centerToggle=panel.locator('[data-action="dock-system-tray"]');
        assert.equal(await centerToggle.getAttribute('aria-checked'),'false');
        await centerToggle.click();
        await page.waitForFunction(()=>dockFixture.state.systemTray===true);
        assert.equal(await centerToggle.getAttribute('aria-checked'),'true');
        assert.ok(await page.evaluate(()=>dockFixture.commands.includes('v1|dock|systemTray|true')),
          'the relocated control center toggle keeps its existing native command');
        assert.equal(await page.locator('#dock-launchpad-icon-scale-number').inputValue(),'50',
          'the native confirmed launchpad setting survives unrelated changes');
        const overflow=await page.evaluate(()=>document.documentElement.scrollWidth>innerWidth);
        assert.equal(overflow,false,'layout fits the viewport');
        await page.screenshot({path:path.join(harness.output,`dock-layout-${language}-${width}.png`),fullPage:true});
        await page.locator('[data-action="dock-reset"]').click();
        await page.waitForFunction(()=>window.dockFixture.state.position===50&&window.dockFixture.state.iconSpacing===10);
        assert.equal(await page.locator('#dock-position').count(),0);
        assert.equal(await page.locator('#dock-launchpad-scale-number').inputValue(),'100');
        assert.equal(await page.locator('#dock-launchpad-icon-scale-number').inputValue(),'100',
          'Dock reset retains its existing defaults');
        await panel.locator('[data-action="back"]').click();
        await page.locator('[data-open="dock"]').click();
        await page.locator('#dock-bottom-offset').waitFor();
        assert.equal(await panel.locator('[data-dock-material]').count(),4);
        assert.equal(await panel.locator('#dock-launchpad-scale-number').inputValue(),'100');
      } finally {await page.close();}
    }
  } finally {await harness.close();}
});
