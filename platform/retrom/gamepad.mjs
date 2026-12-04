// Retrom additions: Zlib license.
// Strict 1-to-1 W3C Standard Gamepad -> SDL2 GameController state reader.
// Zero keyboard fallback or game-specific remapping.

export const MAX_GAMEPAD_SLOTS = 4;

// W3C Standard Gamepad button index -> SDL_GameControllerButton bit position (0..14)
export const W3C_TO_SDL_BUTTON_MAP = Object.freeze([
  [0, 0],   // Bottom face (A / Cross) -> SDL_CONTROLLER_BUTTON_A
  [1, 1],   // Right face (B / Circle) -> SDL_CONTROLLER_BUTTON_B
  [2, 2],   // Left face (X / Square) -> SDL_CONTROLLER_BUTTON_X
  [3, 3],   // Top face (Y / Triangle) -> SDL_CONTROLLER_BUTTON_Y
  [8, 4],   // Back / Select -> SDL_CONTROLLER_BUTTON_BACK
  [16, 5],  // Guide / Home -> SDL_CONTROLLER_BUTTON_GUIDE
  [9, 6],   // Start -> SDL_CONTROLLER_BUTTON_START
  [10, 7],  // Left Stick Press -> SDL_CONTROLLER_BUTTON_LEFTSTICK
  [11, 8],  // Right Stick Press -> SDL_CONTROLLER_BUTTON_RIGHTSTICK
  [4, 9],   // L1 / LB -> SDL_CONTROLLER_BUTTON_LEFTSHOULDER
  [5, 10],  // R1 / RB -> SDL_CONTROLLER_BUTTON_RIGHTSHOULDER
  [12, 11], // D-Pad Up -> SDL_CONTROLLER_BUTTON_DPAD_UP
  [13, 12], // D-Pad Down -> SDL_CONTROLLER_BUTTON_DPAD_DOWN
  [14, 13], // D-Pad Left -> SDL_CONTROLLER_BUTTON_DPAD_LEFT
  [15, 14], // D-Pad Right -> SDL_CONTROLLER_BUTTON_DPAD_RIGHT
]);

function clampAxis(value) {
  const n = Number(value);
  if (!Number.isFinite(n)) return 0;
  return Math.max(-1, Math.min(1, n));
}

function clampTrigger(btn) {
  if (!btn) return 0;
  const v = Number(btn.value);
  if (Number.isFinite(v) && v > 0) return Math.max(0, Math.min(1, v));
  return btn.pressed ? 1 : 0;
}

function isButtonPressed(btn) {
  if (!btn) return false;
  return Boolean(btn.pressed || Number(btn.value) >= 0.5);
}

/**
 * Sample up to MAX_GAMEPAD_SLOTS connected W3C Standard Gamepads.
 * Returns fixed-length array of slot snapshots ready for _retrom_set_gamepad_state.
 */
export function sampleStandardGamepads(rawPads) {
  const slots = [];
  const pads = Array.isArray(rawPads) || (rawPads && typeof rawPads.length === "number")
    ? rawPads
    : [];

  for (let i = 0; i < MAX_GAMEPAD_SLOTS; i++) {
    const pad = pads[i];
    if (!pad || pad.connected === false) {
      slots.push({
        slot: i,
        connected: false,
        buttonsMask: 0,
        lx: 0,
        ly: 0,
        rx: 0,
        ry: 0,
        lt: 0,
        rt: 0,
      });
      continue;
    }

    const buttons = pad.buttons || [];
    const axes = pad.axes || [];
    let buttonsMask = 0;
    for (const [w3cIdx, sdlBit] of W3C_TO_SDL_BUTTON_MAP) {
      if (isButtonPressed(buttons[w3cIdx])) {
        buttonsMask |= 1 << sdlBit;
      }
    }

    slots.push({
      slot: i,
      connected: true,
      buttonsMask,
      lx: clampAxis(axes[0] ?? 0),
      ly: clampAxis(axes[1] ?? 0),
      rx: clampAxis(axes[2] ?? 0),
      ry: clampAxis(axes[3] ?? 0),
      lt: clampTrigger(buttons[6]),
      rt: clampTrigger(buttons[7]),
    });
  }

  return slots;
}

export function createGamepadBridge(pushSlot, releaseAll) {
  const prev = Array.from({length: MAX_GAMEPAD_SLOTS}, () => null);

  const poll = (navigatorObj = globalThis.navigator) => {
    let rawPads = [];
    if (navigatorObj && typeof navigatorObj.getGamepads === "function") {
      try {
        rawPads = navigatorObj.getGamepads() || [];
      } catch {
        rawPads = [];
      }
    }
    const snapshots = sampleStandardGamepads(rawPads);
    for (let i = 0; i < MAX_GAMEPAD_SLOTS; i++) {
      const s = snapshots[i];
      const p = prev[i];
      if (
        !p ||
        p.connected !== s.connected ||
        p.buttonsMask !== s.buttonsMask ||
        p.lx !== s.lx ||
        p.ly !== s.ly ||
        p.rx !== s.rx ||
        p.ry !== s.ry ||
        p.lt !== s.lt ||
        p.rt !== s.rt
      ) {
        prev[i] = s;
        pushSlot(
          s.slot,
          s.connected ? 1 : 0,
          s.buttonsMask,
          s.lx,
          s.ly,
          s.rx,
          s.ry,
          s.lt,
          s.rt,
        );
      }
    }
  };

  const release = () => {
    for (let i = 0; i < MAX_GAMEPAD_SLOTS; i++) {
      if (prev[i]?.connected) {
        prev[i] = {
          slot: i,
          connected: true,
          buttonsMask: 0,
          lx: 0,
          ly: 0,
          rx: 0,
          ry: 0,
          lt: 0,
          rt: 0,
        };
      }
    }
    releaseAll();
  };

  return {poll, release};
}
