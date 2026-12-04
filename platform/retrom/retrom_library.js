/* Retrom JS library overrides for love.wasm.
 *
 * 1. Override WasmFS stdin reader so libwasmfs never emits window.prompt()
 *    in love.js.
 * 2. Expose main-thread OpenAL WebAudio context controls (resume on user
 *    gesture, suspend on pause, close on teardown).
 */
addToLibrary({
  _wasmfs_stdin_get_char: () => -1,

  retrom_openal_resume_all__deps: ['$AL'],
  retrom_openal_resume_all: () => {
    if (typeof AL === 'undefined' || !AL.contexts) return 0;
    let resumed = 0;
    for (const id of Object.keys(AL.contexts)) {
      const ctx = AL.contexts[id];
      const ac = ctx && ctx.audioCtx;
      if (ac && ac.state === 'suspended' && typeof ac.resume === 'function') {
        try {
          ac.resume().catch(() => {});
          resumed++;
        } catch {}
      }
    }
    return resumed;
  },

  retrom_openal_suspend_all__deps: ['$AL'],
  retrom_openal_suspend_all: () => {
    if (typeof AL === 'undefined' || !AL.contexts) return 0;
    let suspended = 0;
    for (const id of Object.keys(AL.contexts)) {
      const ctx = AL.contexts[id];
      const ac = ctx && ctx.audioCtx;
      if (ac && ac.state === 'running' && typeof ac.suspend === 'function') {
        try {
          ac.suspend().catch(() => {});
          suspended++;
        } catch {}
      }
    }
    return suspended;
  },

  retrom_openal_close_all__deps: ['$AL'],
  retrom_openal_close_all: () => {
    if (typeof AL === 'undefined' || !AL.contexts) return 0;
    // Detach active context and neutralize WebAudio node mutators first so any
    // late queued main-thread OpenAL callbacks never touch a closed AudioContext.
    AL.currentCtx = null;
    AL.initSourcePanner = () => {};
    AL.setSourceState = () => {};
    AL.updateSourceGlobal = () => {};
    AL.updateSourceSpace = () => {};
    AL.scheduleContextAudio = () => {};
    const ids = Object.keys(AL.contexts);
    const audioContexts = [];
    for (const id of ids) {
      const ctx = AL.contexts[id];
      delete AL.contexts[id];
      if (!ctx) continue;
      if (ctx.interval) {
        try { clearInterval(ctx.interval); } catch {}
        ctx.interval = null;
      }
      ctx.sources = {};
      if (ctx.audioCtx) {
        audioContexts.push(ctx.audioCtx);
      }
    }
    let closed = 0;
    for (const ac of audioContexts) {
      if (ac && ac.state !== 'closed' && typeof ac.close === 'function') {
        try {
          ac.close().catch(() => {});
          closed++;
        } catch {}
      }
    }
    return closed;
  },
});
