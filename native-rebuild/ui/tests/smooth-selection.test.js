import test from 'node:test';
import assert from 'node:assert/strict';
import {followSelection} from '../interaction-motion.js';

const DIMENSIONS = ['x', 'y', 'width', 'height'];

function assertClose(actual, expected, tolerance = 1e-6, label = '') {
  assert.ok(
    Number.isFinite(actual) && Math.abs(actual - expected) <= tolerance,
    `${label ? label + ': ' : ''}expected ${actual} to be within ${tolerance} of ${expected}`
  );
}

function parseFrameTransform(frame) {
  assert.ok(frame && typeof frame.transform === 'string', `expected keyframe object with transform string, got ${JSON.stringify(frame)}`);
  const match = /^translate3d\(([^,]+)px,([^,]+)px,0\) scale\(([^,]+),([^)]+)\)$/.exec(frame.transform);
  assert.ok(match, `unexpected frame transform format: ${frame.transform}`);
  return {
    x: Number(match[1]),
    y: Number(match[2]),
    sx: Number(match[3]),
    sy: Number(match[4]),
  };
}

test('followSelection matches start, end, default duration and sampled frame endpoints', () => {
  const from = {x: 12, y: 24, width: 120, height: 36};
  const to = {x: 180, y: 96, width: 200, height: 48};
  const flight = followSelection(from, to);

  assert.equal(flight.duration, 340);
  assert.equal(flight.frames.length, Math.ceil(340 * 120 / 1000) + 1);

  const start = flight.at(0);
  for (const key of DIMENSIONS) {
    assertClose(start.box[key], from[key], 1e-9, `start.box.${key}`);
    assertClose(start.velocity[key], 0, 1e-9, `start.velocity.${key}`);
  }

  const end = flight.at(flight.duration);
  const pastEnd = flight.at(flight.duration + 120);
  assert.deepEqual(end, {box: to, velocity: {}});
  assert.deepEqual(pastEnd, {box: to, velocity: {}});

  const firstFrame = parseFrameTransform(flight.frames[0]);
  assertClose(firstFrame.x, from.x, 1e-9, 'frames[0].x');
  assertClose(firstFrame.y, from.y, 1e-9, 'frames[0].y');
  assertClose(firstFrame.sx, from.width / to.width, 1e-9, 'frames[0].sx');
  assertClose(firstFrame.sy, from.height / to.height, 1e-9, 'frames[0].sy');

  const lastFrame = parseFrameTransform(flight.frames.at(-1));
  assertClose(lastFrame.x, to.x, 1e-9, 'frames[-1].x');
  assertClose(lastFrame.y, to.y, 1e-9, 'frames[-1].y');
  assertClose(lastFrame.sx, 1, 1e-9, 'frames[-1].sx');
  assertClose(lastFrame.sy, 1, 1e-9, 'frames[-1].sy');

  const custom = followSelection(from, to, {}, 200);
  assert.equal(custom.duration, 200);
  assert.equal(custom.frames.length, Math.ceil(200 * 120 / 1000) + 1);
  assert.deepEqual(custom.at(200), {box: to, velocity: {}});
});

test('followSelection preserves position and velocity continuity across mid-flight reversal', () => {
  const start = {x: 10, y: 20, width: 100, height: 32};
  const targetA = {x: 210, y: 140, width: 180, height: 56};
  const targetC = {x: 40, y: -10, width: 88, height: 28};
  const initial = followSelection(start, targetA);

  const mid = initial.at(80);
  for (const key of DIMENSIONS) {
    assert.ok(Math.abs(mid.velocity[key]) > 1, `expected active velocity on ${key}, got ${mid.velocity[key]}`);
  }

  for (const nextTarget of [start, targetC]) {
    const reversed = followSelection(mid.box, nextTarget, mid.velocity);
    const revStart = reversed.at(0);
    const dtMs = 0.01;
    const justAfter = reversed.at(dtMs);

    for (const key of DIMENSIONS) {
      assertClose(revStart.box[key], mid.box[key], 1e-9, `reversed start box.${key}`);
      assertClose(revStart.velocity[key], mid.velocity[key], 1e-9, `reversed start velocity.${key}`);
      const numericVelocity = (justAfter.box[key] - revStart.box[key]) / (dtMs / 1000);
      assertClose(numericVelocity, mid.velocity[key], Math.max(0.5, Math.abs(mid.velocity[key]) * 0.02), `C1 slope ${key}`);
    }

    const revEnd = reversed.at(reversed.duration);
    assert.deepEqual(revEnd, {box: nextTarget, velocity: {}});
  }
});

test('followSelection animates horizontal, vertical, and size dimensions independently and together', () => {
  const horiz = followSelection(
    {x: 0, y: 50, width: 80, height: 40},
    {x: 240, y: 50, width: 80, height: 40}
  );
  const hMid = horiz.at(70);
  assert.ok(hMid.box.x > 0 && hMid.box.x < 240, 'horizontal x progresses');
  assert.ok(hMid.velocity.x > 0, 'horizontal velocity is positive');
  assertClose(hMid.box.y, 50, 1e-9, 'horizontal y stays fixed');
  assertClose(hMid.velocity.y, 0, 1e-9, 'horizontal vy stays zero');
  assertClose(hMid.box.width, 80, 1e-9, 'horizontal width stays fixed');
  assertClose(hMid.box.height, 40, 1e-9, 'horizontal height stays fixed');

  const vert = followSelection(
    {x: 32, y: 0, width: 160, height: 36},
    {x: 32, y: 200, width: 160, height: 36}
  );
  const vMid = vert.at(70);
  assert.ok(vMid.box.y > 0 && vMid.box.y < 200, 'vertical y progresses');
  assert.ok(vMid.velocity.y > 0, 'vertical velocity is positive');
  assertClose(vMid.box.x, 32, 1e-9, 'vertical x stays fixed');
  assertClose(vMid.velocity.x, 0, 1e-9, 'vertical vx stays zero');
  assertClose(vMid.box.width, 160, 1e-9, 'vertical width stays fixed');
  assertClose(vMid.box.height, 36, 1e-9, 'vertical height stays fixed');

  const resize = followSelection(
    {x: 16, y: 24, width: 64, height: 28},
    {x: 96, y: 120, width: 192, height: 56}
  );
  const rMid = resize.at(75);
  assert.ok(rMid.box.x > 16 && rMid.box.x < 96, 'resize x progresses');
  assert.ok(rMid.box.y > 24 && rMid.box.y < 120, 'resize y progresses');
  assert.ok(rMid.box.width > 64 && rMid.box.width < 192, 'resize width progresses');
  assert.ok(rMid.box.height > 28 && rMid.box.height < 56, 'resize height progresses');
  const nearEnd = resize.at(320);
  for (const key of DIMENSIONS) {
    assertClose(nearEnd.box[key], {x: 96, y: 120, width: 192, height: 56}[key], 2, `nearEnd.${key}`);
  }

  const midFrame = parseFrameTransform(resize.frames[Math.floor(resize.frames.length / 2)]);
  assert.ok(midFrame.sx > 0 && midFrame.sx < 1.05, 'scale x stays finite and valid');
  assert.ok(midFrame.sy > 0 && midFrame.sy < 1.05, 'scale y stays finite and valid');
  assert.ok(Number.isFinite(midFrame.x) && Number.isFinite(midFrame.y), 'translate stays finite');

  const zeroTarget = followSelection(
    {x: 0, y: 0, width: 20, height: 10},
    {x: 0, y: 0, width: 0, height: 0}
  );
  for (const frame of zeroTarget.frames) {
    const parsed = parseFrameTransform(frame);
    assert.ok(Number.isFinite(parsed.sx) && Number.isFinite(parsed.sy), 'zero target scale remains finite');
  }
});
