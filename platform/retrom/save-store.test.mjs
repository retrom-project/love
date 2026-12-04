import assert from "node:assert/strict";
import test from "node:test";

import {SaveStore, maxSaveFiles, maxSaveRawBytes, normalizeSavePath} from "./save-store.mjs";

test("normalizeSavePath preserves case and strips leading slashes", () => {
  assert.equal(normalizeSavePath("/love/Gravity Circuit/Save1.sav"), "love/Gravity Circuit/Save1.sav");
  assert.equal(normalizeSavePath("love/Balatro/1/profile.jkr"), "love/Balatro/1/profile.jkr");
  assert.throws(() => normalizeSavePath(""), /LOVE_SAVE_PATH_INVALID/);
  assert.throws(() => normalizeSavePath("../escape"), /LOVE_SAVE_PATH_INVALID/);
  assert.throws(() => normalizeSavePath("a/./b"), /LOVE_SAVE_PATH_INVALID/);
  assert.throws(() => normalizeSavePath("a\\b"), /LOVE_SAVE_PATH_INVALID/);
  assert.throws(() => normalizeSavePath("C:foo"), /LOVE_SAVE_PATH_INVALID/);
  assert.throws(() => normalizeSavePath("bad\x00name"), /LOVE_SAVE_PATH_INVALID/);
});

test("SaveStore tracks case-sensitive saves, revisions, acknowledge, and clean restore", () => {
  const store = new SaveStore("game-1");
  assert.deepEqual(store.status(), {progress: false, revision: "0", changed: false});
  assert.throws(() => store.export(), /LOVE_NO_SAVE/);

  // Empty file does not count as progress
  store.write("love/Game/empty.dat", new Uint8Array());
  assert.deepEqual(store.status(), {progress: false, revision: "1", changed: false});

  // Non-empty file marks progress & changed
  const payload = new Uint8Array([1, 2, 3, 4]);
  store.write("love/Game/SlotA.sav", payload);
  store.write("love/Game/slota.sav", new Uint8Array([9, 8]));
  assert.deepEqual(store.status(), {progress: true, revision: "3", changed: true});

  // Identical rewrite is a no-op
  store.write("love/Game/SlotA.sav", new Uint8Array([1, 2, 3, 4]));
  assert.equal(store.status().revision, "3");

  const exported1 = store.export();
  assert.equal(exported1.revision, "3");
  assert.equal(exported1.screenshot, undefined);
  assert.deepEqual(
    exported1.files.map(([p]) => p),
    ["love/Game/SlotA.sav", "love/Game/empty.dat", "love/Game/slota.sav"],
  );
  assert.deepEqual(exported1.files[0][1], payload);

  // Second export at same revision returns screenshot: UNCHANGED
  const exported2 = store.export();
  assert.equal(exported2.screenshot, "UNCHANGED");

  // Acknowledge clears changed
  store.acknowledge("2"); // stale rev ignored
  assert.equal(store.status().changed, true);
  store.acknowledge("3");
  assert.deepEqual(store.status(), {progress: true, revision: "3", changed: false});

  // Clean new-launch restore
  const restored = new SaveStore("game-1", exported1.files);
  assert.deepEqual(restored.status(), {progress: true, revision: "0", changed: false});
  assert.deepEqual(restored.entries().map((e) => e.path), [
    "love/Game/SlotA.sav",
    "love/Game/empty.dat",
    "love/Game/slota.sav",
  ]);
  assert.deepEqual(restored.entries()[0].bytes, payload);

  // Removing file advances revision
  restored.remove("love/Game/slota.sav");
  assert.equal(restored.status().revision, "1");
  assert.equal(restored.status().changed, true);
});

test("SaveStore enforces file count and raw byte limits", () => {
  const store = new SaveStore("limit-test");
  assert.throws(
    () => store.write("love/Big/huge.bin", new Uint8Array(maxSaveRawBytes + 1)),
    /LOVE_SAVE_LIMIT/,
  );
  assert.equal(store.entries().length, 0);

  const many = new SaveStore("many");
  for (let i = 0; i < maxSaveFiles; i++) {
    many.write(`love/Many/f${i}.dat`, new Uint8Array([1]));
  }
  assert.throws(() => many.write("love/Many/overflow.dat", new Uint8Array([1])), /LOVE_SAVE_LIMIT/);
});
