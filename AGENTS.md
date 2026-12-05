# LÖVE Retrom Fork Guide

This repository is the Retrom WebAssembly fork of `love2d/love` (`11.5`, zlib License) for running generic LÖVE 11.x games in Retrom over Content I/O v1.

## Branching & Provenance

- `upstream/11.5` mirrors upstream `love2d/love` tag `11.5` (`6eb8d546736d5915a8b5af30b2cf33456dfdcb1a`); never commit Retrom patches onto it.
- `retrom/11.5` is the Retrom maintenance branch. Working branches (`feat/*`, `fix/*`, `build/*`) branch from and merge into `retrom/11.5`.
- Releases use annotated tags matching `retrom-core-11.5-rN` (or `-rc.N` prereleases).
- Keep the engine strictly generic across all LÖVE 11.x games: zero per-game whitelists, title/filename/hash branches, or game-specific workarounds.

## Architecture Boundaries

- Built with pinned Emscripten 6.0.9 (`-pthread -sPROXY_TO_PTHREAD=1 -sPTHREAD_POOL_SIZE=32 -sOFFSCREEN_FRAMEBUFFER=1 -sWASMFS=1 -sMIN_WEBGL_VERSION=2 -sMAX_WEBGL_VERSION=2 -sFULL_ES2=1 -sFULL_ES3=1 -lopenal`).
- Uses PUC-Rio Lua 5.1.5 (patched with Lua 5.2 `goto`/`::label::` and an embedded in-memory `luajit-decompiler-v2` loader transparently accepting `\x1bLJ\x01` and `\x1bLJ\x02` LuaJIT bytecode chunks) plus statically linked LuaJIT API compatibility layers registered inside `luaopen_love` (shared by main and `love.thread` Lua states): `bit` (full LuaBitOp 1.0.2 API), `ffi` (`cffi-lua` 0.2.4 + `libffi` 3.4.7), `table.new`, `table.clear`, and a `jit` compat table (`arch="wasm32"`, `os="Web"`, `status()=false`).
- Generic 2-path shader compilation (`src/retrom_glsl_lower.cpp`): compiles compliant ESSL shaders directly; on ESSL validation failure, parses desktop GLSL via LÖVE's bundled `glslang` AST and emits strict `#version 300 es` GLSL while extracting and applying uniform default initializers after program link.
- `/game` mounts a read-only custom WasmFS backend (`src/retrom_wasmfs.cpp`) with O(1) exact + ASCII-case-insensitive directory lookup and a bounded 16 MiB (64 x 256 KiB) block LRU backed by Retrom's `SharedArrayBuffer` Content I/O bridge (`IndexedProjectContent`). Supports both extracted directories (`main.lua` at root) and single root `*.love` archives via PhysicsFS lazy Range reads.
- `/save` mounts a thread-safe writable tracking WasmFS backend (`XDG_DATA_HOME=/save`), capturing writes/flushes/renames/deletes from both main and `love.thread` save workers into JS `SaveStore` (`love-host-v1`) and seeding restored saves prior to `main()`.
- Browser native `window.alert`, `window.confirm`, `window.prompt`, `SDL_ShowSimpleMessageBox`, and `SDL_ShowMessageBox` are strictly forbidden and verified absent from built JS output.
- W3C Standard Gamepad input maps strictly 1-to-1 into SDL2/LÖVE GameController with independent keyboard/mouse input and full input release on pause/blur/exit.

## Candidate Build Interface

- Entrypoint: `.github/rpg-runtime/build-candidate.sh <absolute-empty-output-dir>`
- Invokes `tools/build_retrom_candidate.py` with pinned Emscripten 6.0.9, verifies zero native dialog calls in built JS, runs JS bridge unit tests (`platform/retrom`), builds deterministic `love-source.tar.gz` (mtime=0, uid=0, gid=0), copies `LICENSE` & `THIRD-PARTY-NOTICES.md`, and emits `retrom-core-candidate.json` (`coreId: "love"`, `adapterAbi: "love-host-v1"`).
