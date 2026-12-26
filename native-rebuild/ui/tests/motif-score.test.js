import test from 'node:test';
import assert from 'node:assert/strict';

test('the bridge accepts a score with or without its audible span',async()=>{
  const {validMusicScore}=await import('../bridge.js');
  const score={version:1,type:'music-score',session:1,trackId:'t',hop:0.02,tempo:120,pitch:[600],beats:[0.5]};
  assert.equal(validMusicScore(score),true,'older hosts send no span');
  assert.equal(validMusicScore({...score,start:2.58,end:264.96}),true);
  assert.equal(validMusicScore({...score,start:5,end:2}),false,'span runs forwards');
  assert.equal(validMusicScore({...score,start:1}),false,'both ends or neither');
});
