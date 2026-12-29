import test from 'node:test';
import assert from 'node:assert/strict';
import {mkdir} from 'node:fs/promises';
import path from 'node:path';
import {fileURLToPath} from 'node:url';
import {createBrowserHarness,createFixturePage} from './component-settings-browser.mjs';

test('component and application settings use compact scrollbars without system arrows',{
  skip:process.env.LUME_UI_BROWSER_TESTS!=='1',
},async()=>{
  const output=fileURLToPath(new URL('../../../build-artifacts/native-rebuild/browser/scrollbars/',import.meta.url));
  const harness=await createBrowserHarness(output,undefined,{showScrollbars:true});
  try {
    const {page}=await createFixturePage(harness,{width:760,height:600});
    await page.mouse.move(759,599);
    const check=async(selector,size)=>{
      const target=page.locator(selector);
      await target.waitFor({state:'visible'});
      // Keep the real page's style cascade. Force both axes only on a shallow
      // copy so short content and responsive navigation still exercise both.
      const actual=await target.evaluate(element=>{
        const probe=element.cloneNode(false);
        probe.style.cssText='position:fixed!important;inset:0 auto auto 0!important;display:block!important;'+
          'width:220px!important;height:220px!important;max-height:none!important;overflow:scroll!important;'+
          'border:0!important;padding:0!important;margin:0!important';
        probe.innerHTML='<div style="width:440px;height:2000px"></div>';
        element.after(probe);
        try {
          const css=part=>getComputedStyle(probe,'::-webkit-scrollbar-'+part);
          probe.scrollTop=180;probe.scrollLeft=100;
          return {width:probe.offsetWidth-probe.clientWidth,height:probe.offsetHeight-probe.clientHeight,
            buttons:css('button').display,track:css('track').backgroundColor,thumb:css('thumb').backgroundColor,
            border:css('thumb').borderTopWidth,corner:css('corner').backgroundColor,
            top:probe.scrollTop,left:probe.scrollLeft};
        } finally {probe.remove();}
      });
      assert.deepEqual(actual,{width:size,height:size,buttons:'none',track:'rgba(0, 0, 0, 0)',
        thumb:'rgba(255, 255, 255, 0.14)',border:'0px',corner:'rgba(0, 0, 0, 0)',top:180,left:100},selector);
    };
    await page.evaluate(()=>componentFixture.navigate('dock'));
    await check('.settings',4);
    await check('.settings-side-nav',6);
    await check('.settings-body',4);
    assert.equal(await page.locator('.settings-body').evaluate(el=>{el.scrollTop=180;return el.scrollTop;}),180);
    await page.evaluate(()=>componentFixture.navigate('applicationSettings','general'));
    await check('.application-settings__nav',4);
    await check('.application-settings__panel:visible',4);
    if(process.env.LUME_UI_SCREENSHOT_DIR){
      await mkdir(process.env.LUME_UI_SCREENSHOT_DIR,{recursive:true});
      await page.screenshot({path:path.join(process.env.LUME_UI_SCREENSHOT_DIR,'scrollbar-surfaces.png')});
    }
  } finally {await harness.close();}
});
