import test from 'node:test';
import assert from 'node:assert/strict';
import {validHostMessage,createBridge} from '../bridge.js';
import {initialState,reduce} from '../state.js';
test('desktop expansion does not change the selected style category or create a page preview mode',()=>{
  const state=initialState();
  assert.equal(state.islandStyleWidget,'clock');
  assert.equal(state.dynamicIslandPreviewMode,undefined);
  const message={version:1,type:'dynamicIsland-state',...state.dynamicIsland,expanded:true,
    loadStatus:'loaded',result:'snapshot',error:'',saved:false};
  assert.equal(reduce(state,{type:'host',message}).islandStyleWidget,'clock');
  assert.equal(reduce(state,{type:'host',message}).dynamicIslandPreviewMode,undefined);
});
test('the management bridge rejects retired preview frames and commands',()=>{
  const frame={version:1,type:'dynamicIsland-preview',mode:'compact',shape:'standard',material:'liquid-glass',size:'standard',width:960,height:300,image:'data:image/png;base64,YQ==',error:''};
  assert.equal(validHostMessage(frame), false);
  assert.equal(reduce(initialState(),{type:'host',message:frame}).dynamicIslandPreview, undefined);
  const bridge=createBridge({postMessage:assert.fail});
  for(const value of ['compact','expanded','stop','start']) {
    assert.equal(bridge.send('dynamicIsland','preview',value), false);
  }
});
