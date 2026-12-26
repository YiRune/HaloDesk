import test from 'node:test';
import assert from 'node:assert/strict';
import {createBridge, validHostMessage} from '../bridge.js';
import {islandPage} from '../dynamic-island.js';
import {initialState} from '../state.js';

test('the island no longer exposes clipboard history or file staging', () => {
  const legacy = {version:1, type:'island-tools-state', revision:1, items:[], stashCount:0,
    preferences:{clipboardEnabled:true, stashEnabled:true, clipboardLimit:20},
    result:'snapshot', saved:false, error:''};
  assert.equal(validHostMessage(legacy), false);
  const bridge = createBridge({postMessage:assert.fail});
  assert.equal(bridge.islandTools, undefined);
  const markup = islandPage({...initialState(), islandTools:legacy});
  assert.match(markup, /data-tab="notifications"/);
  assert.doesNotMatch(markup, /data-tab="tools"|data-island-tool|clipboardEnabled|stashEnabled/);
});
