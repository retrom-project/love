#!/usr/bin/env node
/**
 * Headless Chromium boot smoke test for the Retrom LÖVE 11.5 WebAssembly core.
 *
 * Uses a self-contained MIT test fixture (no third-party game assets) exercising:
 * - WebGL2 canvas boot + rendering + non-blank glReadPixels screenshot
 * - LuaBitOp (`bit`), `ffi` (`ffi.cdef`, `ffi.new`, `ffi.copy`, `ffi.string`, `ffi.metatype`)
 * - `table.new` / `table.clear`, `jit.off()` / `jit.status()`
 * - Desktop GLSL shader lowering (implicit int->float + uniform default initializer)
 * - `love.thread` worker + Channel round-trip (verifying bit/ffi/jit inside threads too)
 * - `love.filesystem.write` save export + clean new-launch restore
 * - Pause / resume / volume / clean shutdown
 * - Zero console errors / zero page errors / zero WebGL warnings
 */
import assert from "node:assert/strict";
import fs from "node:fs";
import http from "node:http";
import {createRequire} from "node:module";
import path from "node:path";
import {fileURLToPath} from "node:url";

const __dirname = path.dirname(fileURLToPath(import.meta.url));
const artifactsDir = path.resolve(process.argv[2] || "");
if (!artifactsDir || !fs.existsSync(path.join(artifactsDir, "love-bridge.mjs"))) {
  console.error("Usage: node tools/smoke_browser.mjs <candidate-or-release-dir>");
  process.exit(2);
}

function findAncestorTool(relPath) {
  let dir = __dirname;
  for (let i = 0; i < 10; i++) {
    const cand = path.join(dir, relPath);
    if (fs.existsSync(cand)) return cand;
    const parent = path.dirname(dir);
    if (parent === dir) break;
    dir = parent;
  }
  return undefined;
}

function loadPlaywright() {
  const candidates = [
    process.env.PLAYWRIGHT_MODULE,
    findAncestorTool("tools/host-browser-playwright-1.61.1/node_modules/playwright"),
    "playwright",
  ].filter(Boolean);
  const req = createRequire(import.meta.url);
  for (const mod of candidates) {
    try {
      return req(mod);
    } catch {}
  }
  throw new Error("Could not locate playwright module");
}

function resolveChromiumExecutable() {
  if (process.env.CHROME_EXECUTABLE && fs.existsSync(process.env.CHROME_EXECUTABLE)) {
    return process.env.CHROME_EXECUTABLE;
  }
  for (const rel of [
    "tools/pfb-browser-node24.22.1-playwright1.61.1-linux-x64/retrom-chrome-for-testing",
    "tools/pfb-browser-node24.22.1-playwright1.61.1-linux-x64/retrom-chrome-for-testing/chrome",
    "tools/pfb-browser-node24.22.1-playwright1.61.1-linux-x64/retrom-chrome-for-testing/chrome-linux64/chrome",
  ]) {
    const p = findAncestorTool(rel);
    if (p && fs.statSync(p).isFile()) return p;
  }
  return undefined;
}

// Self-contained MIT LÖVE test fixture
const FIXTURE_FILES = {
  "conf.lua": `
function love.conf(t)
  t.identity = "RetromSmokeCase"
  t.window.title = "Retrom Smoke"
  t.window.width = 0
  t.window.height = 0
end
`,
  "worker.lua": `
local ch_in = love.thread.getChannel("smoke_in")
local ch_out = love.thread.getChannel("smoke_out")
local bit = require("bit")
local ffi = require("ffi")
assert(jit and jit.status() == false)
jit.off()
local x = ch_in:demand()
local arr = ffi.new("uint8_t[4]", 10, 20, 30, 40)
assert(string.format("%s=%s", "thr", true) == "thr=true")
assert(math.abs(math.log(100, 10) - 2) < 1e-12)
local res = bit.bxor(x, arr[2])
ch_out:push(res)
`,
  "main.lua": `
local bit = require("bit")
local ffi = require("ffi")
local tnew = require("table.new")
local tclear = require("table.clear")

local shader = nil
local restored_ok = false
local thread_val = 0
local frame_n = 0

function love.load()
  -- Check LuaJIT/Lua 5.2+ long-string lexing: [[ inside [[...]] must parse cleanly
  --[[ nested [[ bracket ]]
  local nested_lstr = [[a[[b]]
  assert(nested_lstr == "a[[b", "long-string nested [[ failed")

  -- Check LuaJIT 2.1 stdlib parity: string.format(%s/%q), math.log(x, base), xpcall args, table.unpack
  assert(string.format("%s=%s", "flag", true) == "flag=true", "string.format bool failed")
  local fmt_obj = setmetatable({}, { __tostring = function() return "OBJ" end })
  assert(string.format("%-6s|%s|%s", false, nil, fmt_obj) == "false |nil|OBJ", "string.format flags/nil/__tostring failed")
  assert(string.format("%q,%q,%q", nil, true, 42) == "nil,true,42", "string.format %q failed")
  assert(math.abs(math.log(1000, 10) - 3) < 1e-12, "math.log base 10 failed")
  assert(math.abs(math.log(8, 2) - 3) < 1e-12, "math.log base 2 failed")
  local xok, xsum = xpcall(function(a, b) return a + b end, function(e) return e end, 19, 23)
  assert(xok and xsum == 42, "xpcall extra args failed")
  local u1, u2 = table.unpack({11, 22})
  assert(u1 == 11 and u2 == 22, "table.unpack failed")

  -- Check jit compat stub
  assert(type(jit) == "table" and jit.status() == false, "jit stub missing")
  jit.off()
  jit.on()
  jit.opt.start()

  -- Check LuaBitOp
  assert(bit.band(0xFF0F, 0x0FFF) == 0x0F0F, "bit.band failed")
  assert(bit.lshift(1, 8) == 256, "bit.lshift failed")

  -- Check table.new / table.clear
  local tbl = tnew(4, 2)
  tbl[1] = "hello"
  tbl.k = 42
  tclear(tbl)
  assert(next(tbl) == nil, "table.clear failed")

  -- Check cffi-lua (structs, metatype, new, copy, string)
  ffi.cdef[[
    typedef struct { int32_t x; int32_t y; } SmokePt;
  ]]
  local pt_mt = { __index = { sum = function(self) return self.x + self.y end } }
  local SmokePt = ffi.metatype("SmokePt", pt_mt)
  local p = SmokePt(17, 25)
  assert(p:sum() == 42, "ffi metatype failed")
  local buf = ffi.new("uint8_t[?]", 5)
  ffi.copy(buf, "LOVE!", 5)
  assert(ffi.string(buf, 5) == "LOVE!", "ffi.copy/string failed")
  local bdata = love.data.newByteData("RETROM")
  local bptr = ffi.cast("const uint8_t *", bdata:getFFIPointer())
  assert(bptr ~= nil and ffi.string(bptr, 6) == "RETROM", "Data:getFFIPointer failed")

  -- Check love.thread worker inheriting bit/ffi/jit
  local thr = love.thread.newThread("worker.lua")
  thr:start()
  love.thread.getChannel("smoke_in"):push(0x55)
  thread_val = love.thread.getChannel("smoke_out"):demand(5)
  assert(thread_val == bit.bxor(0x55, 30), "love.thread result mismatch")
  thr:wait()

  -- Check desktop GLSL shader with implicit int->float + uniform default initializer
  shader = love.graphics.newShader([[
    extern float scale = 2;
    extern vec3 tint = vec3(0, 1, 0);
    vec4 effect(vec4 color, Image tex, vec2 tc, vec2 sc) {
      vec4 c = Texel(tex, tc);
      float g = min(1 - c.r + 1 / scale, 1);
      return vec4(tint.r, g * tint.g, tint.b, 1);
    }
  ]])

  -- Check TrueType/default Font glyph atlas creation (LA8 without GL_TEXTURE_SWIZZLE)
  love.graphics.setNewFont(16)

  -- Re-invoke love.window.setMode() after boot (exercises in-place Emscripten resize,
  -- preventing SDL_WindowData UAF on subsequent mouse input or restored settings).
  assert(love.window.setMode(640, 360, {resizable = true, vsync = 1}), "setMode re-invocation failed")

  -- Exercise OpenAL mono source (creates WebAudio PannerNode) so teardown 0-warning is verified.
  local sd = love.sound.newSoundData(2205, 44100, 16, 1)
  for i = 0, 2204 do
    sd:setSample(i, math.sin(i * 0.05) * 0.1)
  end
  local src = love.audio.newSource(sd, "static")
  src:setLooping(true)
  src:play()

  -- Check restored save or write fresh save
  if love.filesystem.getInfo("StateFile.dat") then
    local content = love.filesystem.read("StateFile.dat")
    restored_ok = (content == "SAVED_STATE_V1")
    love.filesystem.write("RestoredOK.txt", restored_ok and "YES" or "NO")
  else
    assert(love.filesystem.write("StateFile.dat", "SAVED_STATE_V1"))
  end
end

local mouse_ok = false
local gp_a_pressed = false
local gp_right_pressed = false
local gp_axis_ok = false
local gp_is_down_ok = false
local gp_written = false

function love.mousepressed(x, y, button)
  if button == 1 and x >= 390 and x <= 450 and y >= 190 and y <= 250 then
    mouse_ok = true
    local tag = restored_ok and "OK2" or "OK1"
    love.filesystem.write("MouseOK.txt", string.format("%s:%d,%d", tag, math.floor(x), math.floor(y)))
  end
end

function love.gamepadpressed(joystick, button)
  assert(joystick:isGamepad(), "virtual joystick must report isGamepad()==true")
  if button == "a" then
    gp_a_pressed = true
    if joystick:isGamepadDown("a") then
      gp_is_down_ok = true
    end
  elseif button == "dpright" then
    gp_right_pressed = true
  end
end

function love.gamepadaxis(joystick, axis, value)
  if axis == "leftx" and value > 0.5 then
    gp_axis_ok = true
  end
end

function love.update()
  if not gp_written and gp_a_pressed and gp_right_pressed and gp_axis_ok and gp_is_down_ok then
    local sticks = love.joystick.getJoysticks()
    if #sticks >= 1 and sticks[1]:isGamepad() then
      local guid = sticks[1]:getGUID()
      local modMap = love.joystick.getGamepadMappingString(guid)
      local stickMap = sticks[1]:getGamepadMappingString()
      local savedMaps = love.joystick.saveGamepadMappings()
      assert(type(modMap) == "string" and modMap:find("a:b0", 1, true) ~= nil, "love.joystick.getGamepadMappingString(guid) missing")
      assert(type(stickMap) == "string" and stickMap:find("dpright:b14", 1, true) ~= nil, "joystick:getGamepadMappingString() missing")
      assert(type(savedMaps) == "string" and savedMaps:find(guid, 1, true) ~= nil, "love.joystick.saveGamepadMappings() missing virtual GUID")
      gp_written = true
      love.filesystem.write("GamepadOK.txt", restored_ok and "OK2" or "OK1")
    end
  end
end

function love.draw()
  frame_n = frame_n + 1
  if restored_ok then
    love.graphics.clear(0.1, 0.2, 0.85, 1.0)
  else
    love.graphics.clear(0.85, 0.15, 0.15, 1.0)
  end
  love.graphics.setShader(shader)
  love.graphics.setColor(1, 1, 1, 1)
  love.graphics.rectangle("fill", 80, 60, 240, 180)
  love.graphics.setShader()
  love.graphics.setColor(1, 1, 1, 1)
  love.graphics.print("RETROM", 10, 320)
end
`,
};

const HTML = `<!doctype html>
<html>
<head><meta charset="utf-8"><title>LÖVE Smoke</title></head>
<body style="margin:0;background:#000">
<div id="wrap" style="width:640px;height:360px">
  <canvas id="c" style="width:100%;height:100%;display:block"></canvas>
</div>
<script type="module">
import {abi, create} from "/artifacts/love-bridge.mjs";

window.__mockPad = {
  id: "Retrom Smoke Standard Gamepad",
  index: 0,
  connected: true,
  mapping: "standard",
  axes: [0, 0, 0, 0],
  buttons: Array.from({length: 17}, () => ({pressed: false, touched: false, value: 0})),
};
Object.defineProperty(navigator, "getGamepads", {
  configurable: true,
  value: () => [window.__mockPad, null, null, null],
});

window.__startSmoke = async (fixtureMap, restoreEntries) => {
  const enc = new TextEncoder();
  const dataMap = new Map();
  const files = [];
  for (const [k, v] of Object.entries(fixtureMap)) {
    const bytes = enc.encode(v);
    dataMap.set(k, bytes);
    files.push({path: k, sizeBytes: bytes.byteLength});
  }
  const restore = restoreEntries
    ? restoreEntries.map(([p, arr]) => [p, new Uint8Array(arr)])
    : null;

  let lastSize = null;
  const canvas = document.getElementById("c");
  const inst = await create({
    canvas,
    files,
    readFile: async (p, offset, length) => {
      const buf = dataMap.get(p);
      if (!buf) throw new Error("ENOENT: " + p);
      return buf.subarray(offset, offset + length);
    },
    identity: "smoke-test",
    restore,
    emscriptenJsURL: "/artifacts/love.js",
    wasmURL: "/artifacts/love.wasm",
    onSize: (w, h) => { lastSize = [w, h]; },
  });

  // Wait for several frames
  const t0 = performance.now();
  while (inst.frames() < 5 && performance.now() - t0 < 15000) {
    await new Promise((r) => setTimeout(r, 25));
  }

  // Exercise virtual W3C Standard Gamepad (A + DPad Right + LeftX=0.75)
  window.__mockPad.buttons[0] = {pressed: true, touched: true, value: 1};
  window.__mockPad.buttons[15] = {pressed: true, touched: true, value: 1};
  window.__mockPad.axes = [0.75, 0, 0, 0];
  await new Promise((r) => setTimeout(r, 120));
  window.__mockPad.buttons[0] = {pressed: false, touched: false, value: 0};
  window.__mockPad.buttons[15] = {pressed: false, touched: false, value: 0};
  window.__mockPad.axes = [0, 0, 0, 0];
  await new Promise((r) => setTimeout(r, 60));

  window.__smokeInst = inst;
  window.__smokeLastSize = () => lastSize;
};

window.__finishSmoke = async () => {
  const inst = window.__smokeInst;
  const lastSize = window.__smokeLastSize();
  const framesBeforePause = inst.frames();

  // Exercise volume + pause + screenshot while paused + resume
  inst.volume(0.5);
  await inst.pause();
  await new Promise((r) => setTimeout(r, 120));
  const framesAtPause1 = inst.frames();
  await new Promise((r) => setTimeout(r, 120));
  const framesAtPause2 = inst.frames();

  const shotBlob = await inst.screenshot();
  const shotBuf = new Uint8Array(await shotBlob.arrayBuffer());
  const shotHeader = Array.from(shotBuf.slice(0, 8));

  // Decode screenshot to confirm non-blank green shader rectangle + clear color
  const bmp = await createImageBitmap(shotBlob);
  const off = document.createElement("canvas");
  off.width = bmp.width;
  off.height = bmp.height;
  const ctx = off.getContext("2d", {willReadFrequently: true});
  ctx.drawImage(bmp, 0, 0);
  const pxBg = Array.from(ctx.getImageData(10, 10, 1, 1).data);
  const pxRect = Array.from(ctx.getImageData(150, 120, 1, 1).data);

  await inst.resume();
  const t1 = performance.now();
  while (inst.frames() <= framesAtPause2 + 2 && performance.now() - t1 < 5000) {
    await new Promise((r) => setTimeout(r, 25));
  }
  const framesAfterResume = inst.frames();

  const status = inst.status();
  const exported = await inst.export();
  const exportedPlain = exported.files.map(([p, u8]) => [p, Array.from(u8)]);
  inst.acknowledge(exported.revision);
  const statusAfterAck = inst.status();

  await inst.close();
  // Wait briefly after close so any late WebAudio/OpenAL warnings surface if present.
  await new Promise((r) => setTimeout(r, 100));

  return {
    abi,
    lastSize,
    framesBeforePause,
    framesAtPause1,
    framesAtPause2,
    framesAfterResume,
    shotSize: shotBuf.byteLength,
    shotHeader,
    shotDims: [bmp.width, bmp.height],
    pxBg,
    pxRect,
    status,
    statusAfterAck,
    exported: exportedPlain,
  };
};
</script>
</body>
</html>`;

const MIME = {
  ".mjs": "application/javascript; charset=utf-8",
  ".js": "application/javascript; charset=utf-8",
  ".wasm": "application/wasm",
  ".html": "text/html; charset=utf-8",
};

const server = http.createServer((req, res) => {
  res.setHeader("Cross-Origin-Opener-Policy", "same-origin");
  res.setHeader("Cross-Origin-Embedder-Policy", "require-corp");
  res.setHeader("Cross-Origin-Resource-Policy", "same-origin");

  const urlPath = (req.url || "/").split("?")[0];
  if (urlPath === "/favicon.ico") {
    res.writeHead(204);
    res.end();
    return;
  }
  if (urlPath === "/") {
    res.writeHead(200, {"Content-Type": MIME[".html"]});
    res.end(HTML);
    return;
  }
  if (urlPath.startsWith("/artifacts/")) {
    const rel = path.basename(urlPath);
    const full = path.join(artifactsDir, rel);
    if (fs.existsSync(full)) {
      const ext = path.extname(rel);
      res.writeHead(200, {"Content-Type": MIME[ext] || "application/octet-stream"});
      fs.createReadStream(full).pipe(res);
      return;
    }
  }
  res.writeHead(404);
  res.end("not found");
});

await new Promise((resolve) => server.listen(0, "127.0.0.1", resolve));
const {port} = server.address();
const baseUrl = `http://127.0.0.1:${port}/`;

const {chromium} = loadPlaywright();
const executablePath = resolveChromiumExecutable();
const browser = await chromium.launch({
  headless: true,
  ...(executablePath ? {executablePath} : {}),
  args: [
    "--use-gl=angle",
    "--use-angle=swiftshader",
    "--enable-unsafe-swiftshader",
    "--ignore-gpu-blocklist",
    "--no-sandbox",
  ],
});

const consoleErrors = [];
const consoleWarnings = [];
const pageErrors = [];
const BENIGN_READPIXELS_PERF_RE =
  /GL Driver Message \(OpenGL, Performance, [^)]+\): GPU stall due to ReadPixels/;

async function runPass(restoreEntries) {
  const context = await browser.newContext({viewport: {width: 800, height: 600}});
  const page = await context.newPage();
  page.on("pageerror", (err) => pageErrors.push(String(err)));
  page.on("console", (msg) => {
    const txt = msg.text();
    if (msg.type() === "error") consoleErrors.push(txt);
    if (
      !BENIGN_READPIXELS_PERF_RE.test(txt) &&
      (msg.type() === "warning" || /WebGL|GL_INVALID|INVALID_OPERATION|INVALID_ENUM|PannerNode|context has been closed/i.test(txt))
    ) {
      consoleWarnings.push(txt);
    }
  });
  await page.goto(baseUrl, {waitUntil: "domcontentloaded"});
  await page.evaluate(
    ({fixture, restore}) => window.__startSmoke(fixture, restore),
    {fixture: FIXTURE_FILES, restore: restoreEntries},
  );
  // Real browser mouse move + click after love.window.setMode() re-invocation
  await page.mouse.move(420, 220);
  await page.mouse.click(420, 220);
  await page.waitForTimeout(120);
  const result = await page.evaluate(() => window.__finishSmoke());
  await context.close();
  return result;
}

try {
  // Pass 1: fresh boot, render, desktop shader lowering, FFI, bit, thread, save export
  const pass1 = await runPass(null);
  assert.equal(pass1.abi, "love-host-v1");
  assert.ok(pass1.framesBeforePause >= 5, `expected >=5 frames, got ${pass1.framesBeforePause}`);
  assert.equal(pass1.framesAtPause1, pass1.framesAtPause2, "frames must stay frozen while paused");
  assert.ok(pass1.framesAfterResume > pass1.framesAtPause2, "frames must advance after resume");
  assert.deepEqual(pass1.shotHeader, [137, 80, 78, 71, 13, 10, 26, 10], "screenshot must be PNG");
  assert.ok(pass1.shotSize > 1000, `screenshot too small: ${pass1.shotSize}`);
  // Pass 1 background is red (~217, 38, 38), rectangle shaded by lowered desktop GLSL has
  // white default tex (c.r=1) -> g = 1 - 1 + 1/scale(2) = 0.5 -> green (0, 128, 0, 255).
  assert.ok(pass1.pxBg[0] > 180 && pass1.pxBg[2] < 80, `unexpected pass1 bg pixel: ${pass1.pxBg}`);
  assert.ok(
    pass1.pxRect[0] < 10 && pass1.pxRect[1] >= 115 && pass1.pxRect[1] <= 140 && pass1.pxRect[2] < 10,
    `unexpected pass1 shader rect pixel: ${pass1.pxRect}`,
  );
  assert.equal(pass1.status.progress, true);
  assert.equal(pass1.status.changed, true);
  assert.equal(pass1.statusAfterAck.changed, false);
  const dec = new TextDecoder();
  const savedMap1 = new Map(pass1.exported.map(([p, arr]) => [p, dec.decode(new Uint8Array(arr))]));
  assert.equal(savedMap1.get("love/RetromSmokeCase/StateFile.dat"), "SAVED_STATE_V1");
  assert.match(savedMap1.get("love/RetromSmokeCase/MouseOK.txt") || "", /^OK1:/, "mouse click after setMode() must reach LÖVE");
  assert.equal(savedMap1.get("love/RetromSmokeCase/GamepadOK.txt"), "OK1", "virtual W3C gamepad must reach LÖVE");

  // Pass 2: clean new browser context restoring Pass 1's exported save
  const pass2 = await runPass(pass1.exported);
  assert.ok(pass2.pxBg[2] > 180 && pass2.pxBg[0] < 80, `expected restored blue bg pixel, got ${pass2.pxBg}`);
  const savedMap2 = new Map(pass2.exported.map(([p, arr]) => [p, dec.decode(new Uint8Array(arr))]));
  assert.equal(savedMap2.get("love/RetromSmokeCase/RestoredOK.txt"), "YES");
  assert.match(savedMap2.get("love/RetromSmokeCase/MouseOK.txt") || "", /^OK2:/, "mouse click after restored setMode() must reach LÖVE");
  assert.equal(savedMap2.get("love/RetromSmokeCase/GamepadOK.txt"), "OK2", "virtual gamepad after restore must reach LÖVE");

  assert.deepEqual(pageErrors, [], `pageErrors: ${pageErrors.join("; ")}`);
  assert.deepEqual(consoleErrors, [], `consoleErrors: ${consoleErrors.join("; ")}`);
  assert.deepEqual(consoleWarnings, [], `consoleWarnings: ${consoleWarnings.join("; ")}`);

  console.log(
    JSON.stringify(
      {
        smokePassed: true,
        pass1: {
          frames: pass1.framesAfterResume,
          size: pass1.lastSize,
          shotDims: pass1.shotDims,
          pxBg: pass1.pxBg,
          pxRect: pass1.pxRect,
          saveFiles: [...savedMap1.keys()],
        },
        pass2: {
          frames: pass2.framesAfterResume,
          pxBg: pass2.pxBg,
          restoredOk: savedMap2.get("love/RetromSmokeCase/RestoredOK.txt"),
        },
      },
      null,
      2,
    ),
  );
} finally {
  await browser.close();
  server.close();
}
