import assert from "node:assert/strict";
import test from "node:test";

import {abi, resolveLoveEntry} from "./bridge.mjs";

test("bridge exports locked love-host-v1 ABI and globalThis.retromLove", () => {
  assert.equal(abi, "love-host-v1");
  assert.equal(globalThis.retromLove.abi, "love-host-v1");
  assert.equal(typeof globalThis.retromLove.create, "function");
});

test("resolveLoveEntry handles root main.lua directory trees and single root .love archives", () => {
  assert.equal(
    resolveLoveEntry([
      {path: "conf.lua", sizeBytes: 120},
      {path: "main.lua", sizeBytes: 512},
      {path: "assets/font.ttf", sizeBytes: 2048},
    ]),
    "/game",
  );
  assert.equal(
    resolveLoveEntry([{path: "demo.love", sizeBytes: 4096}]),
    "/game/demo.love",
  );
  // Root main.lua takes priority even if nested .love files exist
  assert.equal(
    resolveLoveEntry([
      {path: "main.lua", sizeBytes: 100},
      {path: "sub/extra.love", sizeBytes: 200},
    ]),
    "/game",
  );
  // Ambiguous multiple root .love files or missing entrypoint fail fast
  assert.throws(
    () =>
      resolveLoveEntry([
        {path: "a.love", sizeBytes: 100},
        {path: "b.love", sizeBytes: 100},
      ]),
    /LOVE_ENTRY_NOT_FOUND/,
  );
  assert.throws(
    () => resolveLoveEntry([{path: "nested/main.lua", sizeBytes: 100}]),
    /LOVE_ENTRY_NOT_FOUND/,
  );
  assert.throws(() => resolveLoveEntry([]), /LOVE_ENTRY_NOT_FOUND/);
});
