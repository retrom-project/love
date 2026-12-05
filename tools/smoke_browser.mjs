#!/usr/bin/env node
/**
 * Headless Chromium boot smoke test for the Retrom LÖVE 12.0 WebAssembly core.
 *
 * Uses a self-contained MIT test fixture (no third-party game assets) exercising:
 * - WebGL2 canvas boot (`t.version = "12.0"`, `t.graphics.renderers = {"opengl"}`)
 * - LÖVE 12 APIs: `love.graphics.newTextBatch`, `love.graphics.readbackTexture`,
 *   `love.filesystem.mountFullPath` (safe browser rejection of host/non-existent paths)
 * - Shaders, TrueType/HarfBuzz font rendering (`LA8` without `GL_TEXTURE_SWIZZLE`)
 * - LuaBitOp (`bit`), `ffi` (`cffi-lua`), `wrap_ImageData` FFI pixel structs,
 *   `table.new`/`table.clear`/`table.unpack`, `jit` stub, `goto`/`::label::`
 * - Transparent LuaJIT bytecode (`\x1bLJ\x01` and `\x1bLJ\x02`) loading via embedded `ljd2`
 *   (including non-ASCII UTF-8 table keys and control-byte string escapes)
 * - `love.thread` worker + Channel round-trip
 * - OpenAL audio source + 0-warning teardown
 * - 1:1 W3C Standard Gamepad + mouse click after in-place `love.window.setMode()`
 * - 2-pass clean save export & restore + pause / resume / volume / screenshot / exit
 * - Zero console errors / zero page errors / zero WebGL or OpenAL warnings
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

function uleb128(n) {
  const out = [];
  do {
    let b = n & 0x7f;
    n >>>= 7;
    if (n !== 0) b |= 0x80;
    out.push(b);
  } while (n !== 0);
  return out;
}

/**
 * Construct a minimal spec-compliant LuaJIT 2.0 (\x1bLJ\x01) or 2.1 (\x1bLJ\x02)
 * stripped bytecode chunk equivalent to:
 *   local t = {}
 *   t["\xE6\xB5\x8B"] = "\x01\x02OK" .. tag
 *   return t
 * Tests non-ASCII UTF-8 table keys AND control-byte string escapes in ljd2.
 */
function buildLjBytecodeFixture(version, tag) {
  const enc = new TextEncoder();
  const keyBytes = enc.encode("\u6d4b\u8bd5"); // UTF-8 non-ASCII key
  const valBytes = new Uint8Array([0x01, 0x02, ...enc.encode("OK:" + tag)]);

  // Opcode mapping (matching LuaJIT 2.0 vs 2.1)
  const OP_TNEW = version === 1 ? 50 : 52;
  const OP_KSTR = version === 1 ? 37 : 39;
  const OP_TSETS = version === 1 ? 58 : 61;
  const OP_RET1 = version === 1 ? 72 : 76;

  // Instructions (little-endian 32-bit):
  //   0: TNEW  A=0, D=0       (r0 = {})
  //   1: KSTR  A=1, D=0       (r1 = k[0] = valBytes)   -- note: LuaJIT indexes kgc from end: k[sizekgc-1-d]
  //   2: TSETS A=1, B=0, C=1  (r0[k[1]] = r1)
  //   3: RET1  A=0, D=2       (return r0)
  const insAD = (op, a, d) => [op, a, d & 0xff, (d >>> 8) & 0xff];
  const insABC = (op, a, b, c) => [op, a, c, b]; // LuaJIT ABC layout: op, A, C, B
  const bc = [
    ...insAD(OP_TNEW, 0, 0),
    ...insAD(OP_KSTR, 1, 0),
    ...insABC(OP_TSETS, 1, 0, 1),
    ...insAD(OP_RET1, 0, 2),
  ];

  // kgc constants are written in reverse order of d-index:
  //   first written -> d = sizekgc - 1 = 1 (keyBytes)
  //   second written -> d = 0 (valBytes)
  // BCDUMP_KGC_STR = 5 + len
  const kgc = [
    ...uleb128(5 + keyBytes.length),
    ...keyBytes,
    ...uleb128(5 + valBytes.length),
    ...valBytes,
  ];

  const proto = [
    0x02, // BC_PROTO_VARARG
    0x00, // numparams
    0x02, // framesize
    0x00, // sizeuv
    ...uleb128(2), // sizekgc = 2
    ...uleb128(0), // sizekn = 0
    ...uleb128(4), // sizebc = 4
    ...bc,
    ...kgc,
  ];

  const flags = version === 2 ? 0x0a : 0x02; // BC_F_STRIP (| BC_F_FR2 for v2)
  return new Uint8Array([
    0x1b, 0x4c, 0x4a, version, flags,
    ...uleb128(proto.length),
    ...proto,
    0x00,
  ]);
}

const enc = new TextEncoder();

// Self-contained MIT LÖVE 12.0 test fixture
const FIXTURE_FILES = {
  "conf.lua": enc.encode(`
function love.conf(t)
  t.version = "12.0"
  t.identity = "RetromSmoke12"
  t.window.title = "Retrom LÖVE 12 Smoke"
  t.window.width = 0
  t.window.height = 0
  t.graphics.renderers = {"opengl"}
end
`),
  "lj_v1_mod.lua": buildLjBytecodeFixture(1, "V1"),
  "lj_v2_mod.lua": buildLjBytecodeFixture(2, "V2"),
  "worker.lua": enc.encode(`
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
`),
  "main.lua": enc.encode(`
local bit = require("bit")
local ffi = require("ffi")
local tnew = require("table.new")
local tclear = require("table.clear")

local shader = nil
local text_batch = nil
local restored_ok = false
local thread_val = 0
local frame_n = 0

function love.load()
  -- Verify LÖVE 12 version
  local maj, min = love.getVersion()
  assert(maj == 12 and min == 0, "expected LÖVE 12.0, got " .. tostring(maj) .. "." .. tostring(min))

  -- Verify LuaJIT/Lua 5.2+ long-string lexing & goto/::label::
  --[[ nested [[ bracket ]]
  assert([[a[[b]] == "a[[b", "long-string nested [[ failed")
  local goto_acc = 0
  do
    local step = 1
    ::loop_top::
    goto_acc = goto_acc + step
    step = step + 1
    if step <= 4 then
      goto loop_top
    end
    goto after_skip
    goto_acc = -999
    ::after_skip::
  end
  assert(goto_acc == 10, "goto/label failed: " .. tostring(goto_acc))
  -- Verify goto cannot jump over a local to a label before 'until' (Lua 5.2 scoping)
  local bad_until_fn, bad_until_err = loadstring("local n = 1 repeat if n == 1 then goto skip end local x = 42 ::skip:: until x == 42")
  assert(bad_until_fn == nil and type(bad_until_err) == "string", "goto into local before until must fail")
  local ok_end_fn = assert(loadstring("local out = 0 do if true then goto done end local y = 99 out = y ::done:: end return out"))
  assert(ok_end_fn() == 0, "goto to label before end failed")

  -- Verify embedded luajit-decompiler-v2 for both \x1bLJ\x01 and \x1bLJ\x02
  local v1 = require("lj_v1_mod")
  assert(type(v1) == "table" and v1["\u6d4b\u8bd5"] == "\\001\\002OK:V1", "LJ v1 bytecode module failed")
  local v2 = require("lj_v2_mod")
  assert(type(v2) == "table" and v2["\u6d4b\u8bd5"] == "\\001\\002OK:V2", "LJ v2 bytecode module failed")
  local raw_v2 = love.filesystem.read("lj_v2_mod.lua")
  assert(raw_v2:sub(1, 4) == "\\027LJ\\002", "expected raw \\x1bLJ\\x02 bytes")
  local fn_v2 = assert(loadstring(raw_v2, "mem_lj_v2"))
  local res_v2 = fn_v2()
  assert(res_v2["\u6d4b\u8bd5"] == "\\001\\002OK:V2", "loadstring LJ v2 failed")
  -- Verify load(reader_fn) error handling runs inside luaD_pcall cleanly (no uncaught error / leak)
  local load_ok, load_fn, load_err = pcall(load, function() error("boom") end)
  assert(load_ok == true and load_fn == nil and type(load_err) == "string" and load_err:find("boom", 1, true),
    "load(reader) error contract broken")
  local step_n = 0
  local load_ok2, load_fn2, load_err2 = pcall(load, function()
    step_n = step_n + 1
    if step_n == 1 then return "\\027LJ" end
    error("boom2")
  end)
  assert(load_ok2 == true and load_fn2 == nil and type(load_err2) == "string" and load_err2:find("boom2", 1, true),
    "load(binary reader) error contract broken")

  -- Verify LuaJIT 2.1 stdlib parity
  assert(string.format("%s=%s", "flag", true) == "flag=true")
  local fmt_obj = setmetatable({}, { __tostring = function() return "OBJ" end })
  assert(string.format("%-6s|%s|%s", false, nil, fmt_obj) == "false |nil|OBJ")
  assert(string.format("%q,%q,%q", nil, true, 42) == "nil,true,42")
  assert(math.abs(math.log(1000, 10) - 3) < 1e-12)
  local xok, xsum = xpcall(function(a, b) return a + b end, function(e) return e end, 19, 23)
  assert(xok and xsum == 42)
  local u1, u2 = table.unpack({11, 22})
  assert(u1 == 11 and u2 == 22)

  -- Verify jit stub + bit + table.new/clear + cffi-lua + wrap_ImageData FFI
  assert(type(jit) == "table" and jit.status() == false)
  jit.off(); jit.on(); jit.opt.start()
  assert(bit.band(0xFF0F, 0x0FFF) == 0x0F0F)
  local tbl = tnew(4, 2); tbl[1] = "x"; tclear(tbl); assert(next(tbl) == nil)
  ffi.cdef[[ typedef struct { int32_t x; int32_t y; } SmokePt12; ]]
  local SmokePt = ffi.metatype("SmokePt12", { __index = { sum = function(s) return s.x + s.y end } })
  assert(SmokePt(17, 25):sum() == 42)
  local bdata = love.data.newByteData("RETROM12")
  assert(ffi.string(ffi.cast("const uint8_t *", bdata:getFFIPointer()), 8) == "RETROM12")

  -- Verify wrap_ImageData FFI pixel struct cdefs & ffifuncs are registered while methods stay native C
  local imgd = love.image.newImageData(4, 4, "rgba8")
  assert(imgd.ffifuncs ~= nil, "ImageData.ffifuncs missing")
  assert(debug.getinfo(imgd.getPixel, "S").what == "C", "ImageData:getPixel should stay native C when JIT is off")
  imgd:setPixel(1, 1, 0.25, 0.5, 0.75, 1.0)
  local r, g, b, a = imgd:getPixel(1, 1)
  assert(math.abs(r - 0.25) < 0.02 and math.abs(g - 0.5) < 0.02 and math.abs(b - 0.75) < 0.02 and a > 0.99, "ImageData get/setPixel failed")
  local pxptr = ffi.cast("struct ImageData_Pixel_RGBA8 *", imgd:getFFIPointer())
  assert(pxptr[1 * 4 + 1].r >= 60 and pxptr[1 * 4 + 1].g >= 124 and pxptr[1 * 4 + 1].b >= 188, "ImageData_Pixel_RGBA8 cast failed")

  -- Verify safe browser mountFullPath behavior (must cleanly return false for host/non-existent paths)
  assert(love.filesystem.mountFullPath("/nonexistent/host/path", "bad1", "read") == false, "mountFullPath nonexistent must return false")
  assert(love.filesystem.mountFullPath("/etc", "bad2", "read") == false, "mountFullPath /etc must return false")
  assert(love.filesystem.mountFullPath("C:/Windows/System32", "bad3", "read") == false, "mountFullPath win path must return false")
  assert(love.filesystem.mountFullPath("/game", "bad_rw", "readwrite") == false, "mountFullPath /game readwrite must return false")

  -- Verify love.thread worker
  local thr = love.thread.newThread("worker.lua")
  thr:start()
  love.thread.getChannel("smoke_in"):push(0x55)
  thread_val = love.thread.getChannel("smoke_out"):demand(5)
  assert(thread_val == bit.bxor(0x55, 30), "love.thread result mismatch")
  thr:wait()

  -- Verify LÖVE 12 shader + uniform send
  shader = love.graphics.newShader([[
    uniform float scale;
    uniform vec3 tint;
    vec4 effect(vec4 color, Image tex, vec2 tc, vec2 sc) {
      vec4 c = Texel(tex, tc);
      float g = min(1.0 - c.r + 1.0 / scale, 1.0);
      return vec4(tint.r, g * tint.g, tint.b, 1.0);
    }
  ]])
  shader:send("scale", 2.0)
  shader:send("tint", {0.0, 1.0, 0.0})

  -- Verify LÖVE 12 newTextBatch + HarfBuzz/FreeType default font
  local font = love.graphics.newFont(16)
  love.graphics.setFont(font)
  text_batch = love.graphics.newTextBatch(font, "RETROM 12")
  assert(text_batch:getWidth() > 20, "newTextBatch width invalid")

  -- Verify LÖVE 12 readbackTexture on an offscreen Canvas
  local rt = love.graphics.newCanvas(16, 16)
  love.graphics.setCanvas(rt)
  love.graphics.clear(0.2, 0.8, 0.4, 1.0)
  love.graphics.setCanvas()
  local rb = love.graphics.readbackTexture(rt)
  assert(rb ~= nil and rb:getWidth() == 16 and rb:getHeight() == 16, "readbackTexture dimensions invalid")
  local rr, rg, rbv, ra = rb:getPixel(8, 8)
  assert(math.abs(rr - 0.2) < 0.03 and math.abs(rg - 0.8) < 0.03 and math.abs(rbv - 0.4) < 0.03 and ra > 0.98, "readbackTexture pixel mismatch")

  -- Verify in-place love.window.setMode() re-invocation
  assert(love.window.setMode(640, 360, {resizable = true, vsync = 1}), "setMode re-invocation failed")

  -- Exercise OpenAL mono source (0-warning close verification)
  local sd = love.sound.newSoundData(2205, 44100, 16, 1)
  for i = 0, 2204 do
    sd:setSample(i, math.sin(i * 0.05) * 0.1)
  end
  local src = love.audio.newSource(sd, "static")
  src:setLooping(true)
  src:play()

  -- 2-pass save write / restore check
  if love.filesystem.getInfo("StateFile.dat") then
    local content = love.filesystem.read("StateFile.dat")
    restored_ok = (content == "SAVED_STATE_12")
    love.filesystem.write("RestoredOK.txt", restored_ok and "YES" or "NO")
  else
    assert(love.filesystem.write("StateFile.dat", "SAVED_STATE_12"))
  end
end

local gp_a_pressed = false
local gp_right_pressed = false
local gp_axis_ok = false
local gp_is_down_ok = false
local gp_written = false

function love.mousepressed(x, y, button)
  if button == 1 and x >= 390 and x <= 450 and y >= 190 and y <= 250 then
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
      assert(type(modMap) == "string" and modMap:find("a:b0", 1, true) ~= nil)
      assert(type(stickMap) == "string" and stickMap:find("dpright:b14", 1, true) ~= nil)
      assert(type(savedMaps) == "string" and savedMaps:find(guid, 1, true) ~= nil)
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
  love.graphics.draw(text_batch, 10, 320)
end
`),
};

const FIXTURE_SERIALIZED = Object.fromEntries(
  Object.entries(FIXTURE_FILES).map(([k, u8]) => [k, Array.from(u8)]),
);

const HTML = `<!doctype html>
<html>
<head><meta charset="utf-8"><title>LÖVE 12 Smoke</title></head>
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
  const dataMap = new Map();
  const files = [];
  for (const [k, arr] of Object.entries(fixtureMap)) {
    const bytes = new Uint8Array(arr);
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
    identity: "smoke-test-12",
    restore,
    emscriptenJsURL: "/artifacts/love.js",
    wasmURL: "/artifacts/love.wasm",
    onSize: (w, h) => { lastSize = [w, h]; },
  });

  const t0 = performance.now();
  while (inst.frames() < 5 && performance.now() - t0 < 15000) {
    await new Promise((r) => setTimeout(r, 25));
  }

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

  inst.volume(0.5);
  await inst.pause();
  await new Promise((r) => setTimeout(r, 120));
  const framesAtPause1 = inst.frames();
  await new Promise((r) => setTimeout(r, 120));
  const framesAtPause2 = inst.frames();

  const shotBlob = await inst.screenshot();
  const shotBuf = new Uint8Array(await shotBlob.arrayBuffer());
  const shotHeader = Array.from(shotBuf.slice(0, 8));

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
    {fixture: FIXTURE_SERIALIZED, restore: restoreEntries},
  );
  await page.mouse.move(420, 220);
  await page.mouse.click(420, 220);
  await page.waitForTimeout(120);
  const result = await page.evaluate(() => window.__finishSmoke());
  await context.close();
  return result;
}

try {
  const pass1 = await runPass(null);
  assert.equal(pass1.abi, "love-host-v1");
  assert.ok(pass1.framesBeforePause >= 5, `expected >=5 frames, got ${pass1.framesBeforePause}`);
  assert.equal(pass1.framesAtPause1, pass1.framesAtPause2, "frames must stay frozen while paused");
  assert.ok(pass1.framesAfterResume > pass1.framesAtPause2, "frames must advance after resume");
  assert.deepEqual(pass1.shotHeader, [137, 80, 78, 71, 13, 10, 26, 10], "screenshot must be PNG");
  assert.ok(pass1.shotSize > 1000, `screenshot too small: ${pass1.shotSize}`);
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
  assert.equal(savedMap1.get("love/RetromSmoke12/StateFile.dat"), "SAVED_STATE_12");
  assert.match(savedMap1.get("love/RetromSmoke12/MouseOK.txt") || "", /^OK1:/, "mouse click after setMode() must reach LÖVE 12");
  assert.equal(savedMap1.get("love/RetromSmoke12/GamepadOK.txt"), "OK1", "virtual W3C gamepad must reach LÖVE 12");

  const pass2 = await runPass(pass1.exported);
  assert.ok(pass2.pxBg[2] > 180 && pass2.pxBg[0] < 80, `expected restored blue bg pixel, got ${pass2.pxBg}`);
  const savedMap2 = new Map(pass2.exported.map(([p, arr]) => [p, dec.decode(new Uint8Array(arr))]));
  assert.equal(savedMap2.get("love/RetromSmoke12/RestoredOK.txt"), "YES");
  assert.match(savedMap2.get("love/RetromSmoke12/MouseOK.txt") || "", /^OK2:/, "mouse click after restored setMode() must reach LÖVE 12");
  assert.equal(savedMap2.get("love/RetromSmoke12/GamepadOK.txt"), "OK2", "virtual gamepad after restore must reach LÖVE 12");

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
          restoredOk: savedMap2.get("love/RetromSmoke12/RestoredOK.txt"),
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
