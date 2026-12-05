# Third-Party Notices

The Retrom LÖVE WebAssembly core (`love.wasm`, `love.js`, `love-bridge.mjs`) incorporates the following open-source components:

## LÖVE 11.5
- Upstream: https://github.com/love2d/love (tag `11.5`, commit `6eb8d546736d5915a8b5af30b2cf33456dfdcb1a`)
- License: zlib/libpng License (see `LICENSE`)
- Bundled third-party libraries inside LÖVE `src/libraries/`:
  - **Box2D** — zlib License
  - **ddsparse** — zlib License
  - **ENet** — MIT License
  - **glad** — MIT / Public Domain
  - **glslang** — BSD-3-Clause / Apache-2.0 / MIT (Khronos Group)
  - **LodePNG** — zlib License
  - **Lua 5.3 compatibility (`lua53`)** — MIT License
  - **LuaSocket** — MIT License
  - **LZ4** — BSD-2-Clause License
  - **noise1234** — Public Domain
  - **PhysicsFS** — zlib License
  - **stb_image** — MIT / Public Domain
  - **tinyexr** — BSD-3-Clause License
  - **UTF8-CPP** — Boost Software License 1.0
  - **Wuff** — MIT License
  - **xxHash** — BSD-2-Clause License

## Staged Static Dependencies
- **Lua 5.1.5** — https://www.lua.org/ftp/lua-5.1.5.tar.gz — MIT License
- **libffi 3.4.7** — https://github.com/libffi/libffi/releases/download/v3.4.7/libffi-3.4.7.tar.gz — MIT License
- **cffi-lua 0.2.4** — https://github.com/q66/cffi-lua/archive/refs/tags/v0.2.4.tar.gz — MIT License
- **libtheora 1.1.1 (libtheoradec)** — https://downloads.xiph.org/releases/theora/libtheora-1.1.1.tar.gz — BSD-3-Clause License
- **LuaJIT Decompiler v2 (`6a8a0cec48fdf175dddaca5d3fbfe3aa59b5550a`)** — https://github.com/marsinator358/luajit-decompiler-v2 — MIT License (Copyright (C) 2023 marsinator358)

## Emscripten 6.0.9 Ports & Runtime Libraries
- **Emscripten runtime & OpenAL WebAudio shim (`-lopenal`)** — MIT / UIUC NCSA License
- **SDL2 (Emscripten port)** — zlib License
- **FreeType (Emscripten port)** — FreeType License (FTL) / GPLv2
- **zlib (Emscripten port)** — zlib License
- **libogg (Emscripten port)** — BSD-3-Clause License
- **libvorbis (Emscripten port)** — BSD-3-Clause License
- **mpg123 (Emscripten port)** — LGPL-2.1-only (corresponding build scripts & source archive distributed alongside binary artifacts)
- **libmodplug (Emscripten port)** — Public Domain

## Build-Time Bundler
- **esbuild 0.27.0** — MIT License (used only to bundle `love-bridge.mjs`)
