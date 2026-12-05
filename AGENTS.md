# LÖVE 12.0 Retrom Fork Guide

This repository branch is the Retrom WebAssembly fork of `love2d/love` (`12.0`, `main` pinned at `cc711ddd7f7ea4fe6b0f8c3aa280cd1cf96afa14`, zlib License) for running generic LÖVE 12.x games in Retrom over Content I/O v1.

## Branching & Provenance

- `upstream/12.0` mirrors upstream `love2d/love` commit `cc711ddd7f7ea4fe6b0f8c3aa280cd1cf96afa14`; never commit Retrom patches onto it.
- `retrom/12.0` is the Retrom maintenance branch. Working branches (`feat/*`, `fix/*`, `build/*`) branch from and merge into `retrom/12.0`.
- Releases use annotated tags matching `retrom-core-12.0-rN` (or `-rc.N` prereleases).
- Keep the engine strictly generic across all LÖVE 12.x games: zero per-game whitelists, title/filename/hash branches, or game-specific workarounds.

## Architecture Boundaries

- Built with pinned Emscripten 6.0.9 (`-pthread -sPROXY_TO_PTHREAD=1 -sPTHREAD_POOL_SIZE=32 -sOFFSCREEN_FRAMEBUFFER=1 -sWASMFS=1 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFULL_ES2=1 -sFULL_ES3=1 -lopenal`) using SHA-256-pinned CMake source-built SDL3 (3.4.2, patched via `platform/retrom/deps/patch_sdl3.py` to remove native browser dialogs, worker-unsafe `navigator.getGamepads()`, and legacy JSFS `FS.rmdir`), FreeType, HarfBuzz, zlib, libogg, libvorbis, libmodplug, LÖVE 12 bundled `dr` MP3 (no LGPL `mpg123`), and LÖVE 12 bundled `glslang` + `spirv_cross`.
- Uses PUC-Rio Lua 5.1.5 (with LuaJIT 2.1 stdlib parity and Lua 5.2 `goto`/`::label::` support) plus statically linked LuaJIT API compatibility layers registered inside `luaopen_love` (shared by main and `love.thread` Lua states): `bit` (full LuaBitOp 1.0.2 API), `ffi` (`cffi-lua` 0.2.4 + `libffi` 3.4.7), `table.new`, `table.clear`, `table.unpack`, `wrap_ImageData` FFI enabled whenever `ffi` is present, and a `jit` compat table (`arch="wasm32"`, `os="Web"`, `status()=false`).
- Embeds `marsinator358/luajit-decompiler-v2` (MIT, commit `6a8a0cec`) as an in-memory library transparently intercepting `\x1bLJ\x01` and `\x1bLJ\x02` LuaJIT bytecode in `f_parser` (`luaD_protectedparser` in `ldo.c`, covering `conf.lua`, `main.lua`, `require()`, `love.filesystem.load()`, `love.thread`, `load()`, and `loadstring()` with leak-free cleanup).
- `/game` mounts a read-only custom WasmFS backend (`src/retrom_wasmfs.cpp`) with O(1) exact + ASCII-case-insensitive directory lookup and a bounded 16 MiB (64 x 256 KiB) block LRU backed by Retrom's `SharedArrayBuffer` Content I/O bridge (`IndexedProjectContent`). Supports both extracted directories (`main.lua` at root) and single root `*.love` archives via PhysicsFS lazy Range reads.
- `/save` mounts a thread-safe writable tracking WasmFS backend (`XDG_DATA_HOME=/save`), capturing writes/flushes/renames/deletes from both main and `love.thread` save workers into JS `SaveStore` (`love-host-v1`) and seeding restored saves prior to `main()`. Unmodified copies (`>= 1024` bytes) that are byte-for-byte identical to cached read-only `/game` files stay readable/writable in WasmFS `/save` without duplicating static game assets into portable save snapshots.
- `love.filesystem.mountFullPath` restricts browser mounts strictly to existing paths inside `/game` (read-only) and `/save`, returning `false` cleanly for host/non-existent paths without crashing or leaking host filesystem errors.
- Browser native `window.alert`, `window.confirm`, `window.prompt`, `SDL_ShowSimpleMessageBox`, `SDL_ShowMessageBox`, and `SDL_ShowFileDialogWithProperties` are strictly forbidden and verified absent from built JS output.
- W3C Standard Gamepad input maps strictly 1-to-1 into SDL3/LÖVE Gamepad via `RetromVirtualJoystick` with independent keyboard/mouse input and full input release on pause/blur/exit.

## Candidate Build Interface

- Entrypoint: `.github/rpg-runtime/build-candidate.sh <absolute-empty-output-dir>`
- Invokes `tools/build_retrom_candidate.py` with pinned Emscripten 6.0.9, verifies zero native dialog calls in built JS, runs JS bridge unit tests (`platform/retrom`), builds deterministic `love12-source.tar.gz` (mtime=0, uid=0, gid=0), copies `LICENSE` & `THIRD-PARTY-NOTICES.md`, and emits `retrom-core-candidate.json` (`coreId: "love12"`, `adapterAbi: "love-host-v1"`).
