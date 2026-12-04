// Retrom additions: Zlib license.
// love-host-v1 bridge connecting Retrom love-web adapter to the LÖVE 11.5 Emscripten WASM core.

import {createGamepadBridge} from "./gamepad.mjs";
import {SaveStore, cloneUint8Array, isUint8Array} from "./save-store.mjs";

export const abi = "love-host-v1";

export function resolveLoveEntry(files) {
  if (!Array.isArray(files) || files.length === 0) {
    throw new Error("LOVE_ENTRY_NOT_FOUND");
  }
  let hasRootMain = false;
  const rootLoveArchives = [];
  for (const entry of files) {
    if (!entry || typeof entry.path !== "string") continue;
    const p = entry.path;
    if (p.includes("/")) continue;
    if (p === "main.lua" || p.toLowerCase() === "main.lua") {
      hasRootMain = true;
    } else if (p.toLowerCase().endsWith(".love")) {
      rootLoveArchives.push(p);
    }
  }
  if (hasRootMain) {
    return "/game";
  }
  if (rootLoveArchives.length === 1) {
    return `/game/${rootLoveArchives[0]}`;
  }
  throw new Error("LOVE_ENTRY_NOT_FOUND");
}

function rgbaToPngBlob(doc, rgba, width, height) {
  const off = doc.createElement("canvas");
  off.width = width;
  off.height = height;
  const ctx = off.getContext("2d");
  if (!ctx) return Promise.reject(new Error("PLAYER_SCREENSHOT_UNAVAILABLE"));
  const imageData = new ImageData(new Uint8ClampedArray(rgba), width, height);
  ctx.putImageData(imageData, 0, 0);
  return new Promise((resolve, reject) => {
    off.toBlob(
      (blob) =>
        blob && blob.size > 0
          ? resolve(blob)
          : reject(new Error("PLAYER_SCREENSHOT_UNAVAILABLE")),
      "image/png",
    );
  });
}

function resolveInitialDesktopSize(canvas) {
  try {
    const parent = canvas.parentElement;
    const rect =
      (parent && typeof parent.getBoundingClientRect === "function"
        ? parent.getBoundingClientRect()
        : null) ||
      (typeof canvas.getBoundingClientRect === "function"
        ? canvas.getBoundingClientRect()
        : null);
    const w = Math.round(Number(rect?.width || 0));
    const h = Math.round(Number(rect?.height || 0));
    if (w >= 320 && h >= 240) {
      return [Math.min(w, 3840), Math.min(h, 2160)];
    }
  } catch {}
  return [1280, 720];
}

export async function create(options) {
  const {
    canvas,
    files,
    readFile,
    identity,
    restore = null,
    wasmURL,
    emscriptenJsURL,
    onExit,
    onFailure,
    onSize,
  } = options;

  if (!globalThis.crossOriginIsolated || typeof SharedArrayBuffer !== "function") {
    throw new Error("LOVE_ISOLATION_REQUIRED");
  }
  if (!wasmURL || !emscriptenJsURL) {
    throw new Error("LOVE_CORE_ASSETS_MISSING");
  }
  if (!canvas || typeof readFile !== "function") {
    throw new Error("LOVE_OPTIONS_INVALID");
  }

  const entryPath = resolveLoveEntry(files);
  const store = new SaveStore(identity, restore);
  const doc = canvas.ownerDocument || document;
  const win = doc.defaultView || globalThis;

  canvas.id = "canvas";
  canvas.tabIndex = 0;
  canvas.style.outline = "none";

  const focusCanvas = () => {
    try {
      canvas.focus({preventScroll: true});
    } catch {}
  };
  const suppressContextMenu = (e) => e.preventDefault();
  canvas.addEventListener("contextmenu", suppressContextMenu);

  let mod = null;
  let ipcPtr = 0;
  let dataPtr = 0;
  let stopped = false;
  let paused = false;
  let masterVolume = 1;
  let exitReported = false;
  let closing = null;
  let gamepadRaf = 0;
  let readyResolve = null;
  let readyReject = null;
  const readyPromise = new Promise((resolve, reject) => {
    readyResolve = resolve;
    readyReject = reject;
  });

  const gamepad = createGamepadBridge(
    (slot, connected, mask, lx, ly, rx, ry, lt, rt) => {
      if (mod && !stopped && typeof mod._retrom_set_gamepad_state === "function") {
        mod._retrom_set_gamepad_state(slot, connected, mask, lx, ly, rx, ry, lt, rt);
      }
    },
    () => {
      if (mod && typeof mod._retrom_release_all_gamepads === "function") {
        mod._retrom_release_all_gamepads();
      }
    },
  );

  const resumeAudioOnGesture = () => {
    if (stopped || paused || !mod) return;
    try {
      mod._retrom_openal_resume_all?.();
    } catch {}
  };

  const onCanvasPointerDown = () => {
    focusCanvas();
    resumeAudioOnGesture();
  };
  const onDocKeyDown = () => {
    resumeAudioOnGesture();
  };
  const onWindowBlur = () => {
    if (!stopped) gamepad.release();
  };
  const onVisibilityChange = () => {
    if (!stopped && doc.hidden) gamepad.release();
  };

  canvas.addEventListener("pointerdown", onCanvasPointerDown, {capture: true, passive: true});
  canvas.addEventListener("mousedown", onCanvasPointerDown, {capture: true, passive: true});
  doc.addEventListener("keydown", onDocKeyDown, {capture: true, passive: true});
  win.addEventListener?.("blur", onWindowBlur);
  doc.addEventListener("visibilitychange", onVisibilityChange);

  const pollGamepadLoop = () => {
    gamepadRaf = 0;
    if (stopped) return;
    if (mod && !paused) {
      gamepad.poll(win.navigator);
    }
    if (typeof win.requestAnimationFrame === "function") {
      gamepadRaf = win.requestAnimationFrame(pollGamepadLoop);
    }
  };

  const reportFailure = (error) => {
    const err = error instanceof Error ? error : new Error(String(error));
    if (readyReject) {
      const reject = readyReject;
      readyResolve = null;
      readyReject = null;
      reject(err);
    } else if (!stopped) {
      onFailure?.(err);
      void close().catch(() => {});
    }
  };

  const finishContentRead = (stateVal, bytesRead) => {
    if (!mod || !ipcPtr) return;
    const base = ipcPtr >> 2;
    mod.HEAP32[base + 5] = bytesRead | 0;
    Atomics.store(mod.HEAP32, base, stateVal | 0);
    Atomics.notify(mod.HEAP32, base);
  };

  const handleContentRead = () => {
    if (stopped || !mod || !ipcPtr || !dataPtr) {
      finishContentRead(-2, 0);
      return;
    }
    const base = ipcPtr >> 2;
    const fileId = mod.HEAP32[base + 1];
    const offsetLo = mod.HEAP32[base + 2] >>> 0;
    const offsetHi = mod.HEAP32[base + 3] >>> 0;
    const length = mod.HEAP32[base + 4] >>> 0;
    const offset = offsetHi * 4294967296 + offsetLo;
    const entry = files[fileId];
    if (!entry || length === 0 || offset + length > entry.sizeBytes) {
      finishContentRead(-1, 0);
      return;
    }
    try {
      const result = readFile(entry.path, offset, length);
      if (isUint8Array(result)) {
        const bytes = result instanceof Uint8Array ? result : cloneUint8Array(result);
        mod.HEAPU8.set(bytes, dataPtr);
        finishContentRead(2, bytes.byteLength);
        return;
      }
      Promise.resolve(result).then(
        (raw) => {
          if (stopped || !mod) {
            finishContentRead(-2, 0);
            return;
          }
          if (!isUint8Array(raw)) {
            finishContentRead(-1, 0);
            return;
          }
          const bytes = raw instanceof Uint8Array ? raw : cloneUint8Array(raw);
          mod.HEAPU8.set(bytes, dataPtr);
          finishContentRead(2, bytes.byteLength);
        },
        () => {
          finishContentRead(-1, 0);
        },
      );
    } catch {
      finishContentRead(-1, 0);
    }
  };

  const close = () =>
    (closing ??= (async () => {
      stopped = true;
      if (gamepadRaf && typeof win.cancelAnimationFrame === "function") {
        win.cancelAnimationFrame(gamepadRaf);
        gamepadRaf = 0;
      }
      canvas.removeEventListener("pointerdown", onCanvasPointerDown, {capture: true});
      canvas.removeEventListener("mousedown", onCanvasPointerDown, {capture: true});
      canvas.removeEventListener("contextmenu", suppressContextMenu);
      doc.removeEventListener("keydown", onDocKeyDown, {capture: true});
      win.removeEventListener?.("blur", onWindowBlur);
      doc.removeEventListener("visibilitychange", onVisibilityChange);

      if (mod) {
        try {
          mod._retrom_openal_suspend_all?.();
        } catch {}
        try {
          mod._retrom_release_all_gamepads?.();
        } catch {}
        try {
          mod._retrom_remove_event_listeners?.();
        } catch {}
        try {
          mod._retrom_request_shutdown?.();
        } catch {}
        if (ipcPtr) {
          try {
            finishContentRead(-2, 0);
          } catch {}
        }
        await new Promise((r) => setTimeout(r, 80));
        try {
          mod.PThread?.terminateAllThreads?.();
        } catch {}
        // Allow any already-queued main-thread worker mailbox calls to drain
        // before closing WebAudio contexts.
        await new Promise((r) => setTimeout(r, 0));
        try {
          mod._retrom_openal_close_all?.();
        } catch {}
      }
    })());

  const shell = {
    on_content_read: handleContentRead,
    on_save_write: (path, bytes) => {
      if (stopped) return;
      try {
        store.write(path, bytes);
      } catch (error) {
        reportFailure(error);
      }
    },
    on_save_remove: (path) => {
      if (stopped) return;
      try {
        store.remove(path);
      } catch (error) {
        reportFailure(error);
      }
    },
    on_size: (width, height) => {
      if (width > 0 && height > 0) {
        canvas.style.aspectRatio = `${width} / ${height}`;
        onSize?.(width, height);
      }
    },
    on_ready: () => {
      if (readyResolve) {
        const resolve = readyResolve;
        readyResolve = null;
        readyReject = null;
        resolve();
      }
    },
    on_exit: () => {
      if (stopped || exitReported) return;
      exitReported = true;
      onExit?.();
    },
    on_error: (msg) => {
      const cleaned = String(msg || "love runtime error").trim();
      reportFailure(new Error(cleaned || "LOVE_RUNTIME_ERROR"));
    },
  };

  try {
    const factoryMod = await import(/* @vite-ignore */ emscriptenJsURL);
    const createModule = factoryMod.default;
    if (typeof createModule !== "function") {
      throw new Error("LOVE_FACTORY_INVALID");
    }

    const [desktopW, desktopH] = resolveInitialDesktopSize(canvas);
    const moduleConfig = {
      arguments: [entryPath],
      canvas,
      shell,
      mainScriptUrlOrBlob: emscriptenJsURL,
      locateFile: (path) => {
        if (path.endsWith(".wasm")) return wasmURL;
        if (path.endsWith(".js")) return emscriptenJsURL;
        return path;
      },
      preRun: [
        (instance) => {
          if (instance.ENV) {
            instance.ENV.XDG_DATA_HOME = "/save";
            instance.ENV.HOME = "/save";
          }
        },
      ],
      print: () => {},
      printErr: (text) => {
        if (text && !/^\s*$/.test(text)) {
          console.debug("[love]", text);
          if (/^worker sent an error!/i.test(text)) {
            reportFailure(new Error(`LOVE_WORKER_ERROR: ${text}`));
          }
        }
      },
      onAbort: (reason) => {
        reportFailure(new Error(`LOVE_ABORT: ${String(reason)}`));
      },
      onRuntimeInitialized: () => {
        mod = moduleConfig;
        mod._retrom_set_desktop_size?.(desktopW, desktopH);
        mod._retrom_set_master_volume?.(masterVolume);
        // Seed initial W3C Standard Gamepad snapshot before main() so
        // love.joystick.getJoysticks() sees pre-connected controllers on frame 0.
        gamepad.poll(win.navigator);

        ipcPtr = mod._retrom_content_init_shared();
        dataPtr = mod._retrom_content_data_ptr();

        for (const file of files) {
          const pathPtr = mod.stringToNewUTF8(file.path);
          const sizeLo = file.sizeBytes >>> 0;
          const sizeHi = Math.floor(file.sizeBytes / 4294967296) >>> 0;
          mod._retrom_content_add_file(pathPtr, sizeLo, sizeHi);
          mod._free(pathPtr);
        }

        for (const entry of store.entries()) {
          const pathPtr = mod.stringToNewUTF8(entry.path);
          const len = entry.bytes.byteLength;
          const bufPtr = len > 0 ? mod._malloc(len) : 0;
          if (len > 0) {
            mod.HEAPU8.set(entry.bytes, bufPtr);
          }
          mod._retrom_save_seed_file(pathPtr, bufPtr, len);
          mod._free(pathPtr);
          if (bufPtr) mod._free(bufPtr);
        }
      },
    };

    mod = await createModule(moduleConfig);
    await Promise.race([
      readyPromise,
      new Promise((_, reject) =>
        setTimeout(() => reject(new Error("LOVE_STARTUP_TIMEOUT")), 60_000),
      ),
    ]);
    focusCanvas();
    pollGamepadLoop();
  } catch (error) {
    await close();
    throw error;
  }

  const screenshot = async () => {
    if (!stopped && mod && typeof mod._retrom_host_request_screenshot === "function") {
      mod._retrom_host_request_screenshot();
      const deadline = performance.now() + 1500;
      while (performance.now() < deadline && !stopped) {
        const st = mod._retrom_host_get_screenshot_status();
        if (st === 2) {
          const ptr = mod._retrom_host_get_screenshot_ptr();
          const w = mod._retrom_host_get_screenshot_width();
          const h = mod._retrom_host_get_screenshot_height();
          const copy = ptr && w > 0 && h > 0 ? mod.HEAPU8.slice(ptr, ptr + w * h * 4) : null;
          mod._retrom_host_free_screenshot();
          if (copy) {
            return await rgbaToPngBlob(doc, copy, w, h);
          }
          break;
        }
        if (st === -1) {
          mod._retrom_host_free_screenshot();
          break;
        }
        await new Promise((r) => setTimeout(r, 8));
      }
    }
    return await new Promise((resolve, reject) =>
      canvas.toBlob(
        (blob) =>
          blob?.size ? resolve(blob) : reject(new Error("PLAYER_SCREENSHOT_UNAVAILABLE")),
        "image/png",
      ),
    );
  };

  return {
    frames: () => (mod && !stopped ? mod._retrom_get_frame_count() >>> 0 : 0),
    status: () => store.status(),
    acknowledge: (rev) => store.acknowledge(rev),
    export: async () => {
      if (mod && !stopped && typeof mod._retrom_save_flush_all === "function") {
        try {
          mod._retrom_save_flush_all();
        } catch {}
      }
      const result = store.export();
      if (stopped || exitReported) {
        return {...result, screenshot: "UNCHANGED"};
      }
      return result;
    },
    pause: async () => {
      paused = true;
      gamepad.release();
      if (mod && !stopped) {
        mod._retrom_set_paused?.(1);
        mod._retrom_openal_suspend_all?.();
      }
    },
    resume: async () => {
      paused = false;
      if (mod && !stopped) {
        mod._retrom_openal_resume_all?.();
        mod._retrom_set_paused?.(0);
      }
    },
    volume: (value) => {
      const n = Number(value);
      masterVolume = Number.isFinite(n) ? Math.max(0, Math.min(1, n)) : 1;
      if (mod && !stopped) {
        mod._retrom_set_master_volume?.(masterVolume);
      }
    },
    screenshot,
    close,
  };
}

globalThis.retromLove = Object.freeze({abi, create});
