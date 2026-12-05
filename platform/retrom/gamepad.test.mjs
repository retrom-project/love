import assert from "node:assert/strict";
import test from "node:test";

import {createGamepadBridge, sampleStandardGamepads} from "./gamepad.mjs";

function makeStandardPad(overrides = {}) {
  const buttons = Array.from({length: 17}, () => ({pressed: false, value: 0}));
  const axes = [0, 0, 0, 0];
  return {
    connected: true,
    mapping: "standard",
    buttons,
    axes,
    ...overrides,
  };
}

test("sampleStandardGamepads maps W3C Standard Gamepad buttons & axes 1:1 to SDL2 GameController", () => {
  const pad = makeStandardPad();
  pad.buttons[0] = {pressed: true, value: 1};   // A -> bit 0
  pad.buttons[1] = {pressed: true, value: 1};   // B -> bit 1
  pad.buttons[4] = {pressed: true, value: 1};   // L1 -> bit 9
  pad.buttons[5] = {pressed: true, value: 1};   // R1 -> bit 10
  pad.buttons[6] = {pressed: false, value: 0.75}; // LT analog
  pad.buttons[7] = {pressed: true, value: 1.0};   // RT analog
  pad.buttons[8] = {pressed: true, value: 1};   // Back -> bit 4
  pad.buttons[9] = {pressed: true, value: 1};   // Start -> bit 6
  pad.buttons[12] = {pressed: true, value: 1};  // DPad Up -> bit 11
  pad.buttons[16] = {pressed: true, value: 1};  // Guide -> bit 5
  pad.axes = [-0.5, 0.25, 1.5, -2.0];

  const slots = sampleStandardGamepads([pad]);
  assert.equal(slots.length, 4);
  assert.equal(slots[0].connected, true);
  const expectedMask =
    (1 << 0) | (1 << 1) | (1 << 4) | (1 << 5) | (1 << 6) | (1 << 9) | (1 << 10) | (1 << 11);
  assert.equal(slots[0].buttonsMask, expectedMask);
  assert.equal(slots[0].lx, -0.5);
  assert.equal(slots[0].ly, 0.25);
  assert.equal(slots[0].rx, 1);
  assert.equal(slots[0].ry, -1);
  assert.equal(slots[0].lt, 0.75);
  assert.equal(slots[0].rt, 1);
  assert.equal(slots[1].connected, false);
});

test("createGamepadBridge deduplicates unchanged polls and cleanly releases on blur/pause", () => {
  const calls = [];
  let released = 0;
  const bridge = createGamepadBridge(
    (...args) => calls.push(args),
    () => {
      released += 1;
    },
  );

  const pad = makeStandardPad();
  pad.buttons[0] = {pressed: true, value: 1};
  const nav = {getGamepads: () => [pad]};

  bridge.poll(nav);
  assert.equal(calls.length, 4); // initial push for 4 slots
  assert.equal(calls[0][1], 1);
  assert.equal(calls[0][2], 1);

  // Polling identical state does not spam C exports
  bridge.poll(nav);
  assert.equal(calls.length, 4);

  // Release clears cached pressed state so next poll re-pushes if still held
  bridge.release();
  assert.equal(released, 1);
  bridge.poll(nav);
  assert.equal(calls.length, 5);
  assert.equal(calls[4][0], 0);
  assert.equal(calls[4][2], 1);
});
