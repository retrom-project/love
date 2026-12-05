#!/usr/bin/env python3
"""Patch SDL 3.4.2 for Retrom Emscripten PROXY_TO_PTHREAD builds:
1. src/SDL_assert.c: remove native window.prompt() dialog in SDL_PromptAssertion.
2. src/video/emscripten/SDL_emscriptenvideo.c: remove native alert()/DOM dialog in
   Emscripten_ShowMessagebox (Retrom forbids native browser dialogs).
3. src/joystick/emscripten/SDL_sysjoystick.c: disable raw HTML5 navigator.getGamepads()
   calls on PROXY_TO_PTHREAD workers (W3C Standard Gamepads are bridged 1:1 on the main
   thread via RetromVirtualJoystick).
"""
import pathlib
import sys


def patch_once(path: pathlib.Path, old: str, new: str, label: str) -> None:
    text = path.read_text(encoding="utf-8")
    if new in text:
        return
    if old not in text:
        raise SystemExit(f"expected {label} block not found in {path}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: patch_sdl3.py <sdl3-source-dir>", file=sys.stderr)
        return 2
    root = pathlib.Path(sys.argv[1])

    # 1. Remove window.prompt() from SDL_assert.c
    patch_once(
        root / "src/SDL_assert.c",
        """#elif defined(SDL_PLATFORM_EMSCRIPTEN)
        // This is nasty, but we can't block on a custom UI.
        for (;;) {
            bool okay = true;
            /* *INDENT-OFF* */ // clang-format off
            int reply = MAIN_THREAD_EM_ASM_INT({
                var str =
                    UTF8ToString($0) + '\\n\\n' +
                    'Abort/Retry/Ignore/AlwaysIgnore? [ariA] :';
                var reply = window.prompt(str, "i");
                if (reply === null) {
                    reply = "i";
                }
                return reply.length === 1 ? reply.charCodeAt(0) : -1;
            }, message);
            /* *INDENT-ON* */ // clang-format on

            switch (reply) {
            case 'a':
                state = SDL_ASSERTION_ABORT;
                break;
#if 0 // (currently) no break functionality on Emscripten
            case 'b':
                state = SDL_ASSERTION_BREAK;
                break;
#endif
            case 'r':
                state = SDL_ASSERTION_RETRY;
                break;
            case 'i':
                state = SDL_ASSERTION_IGNORE;
                break;
            case 'A':
                state = SDL_ASSERTION_ALWAYS_IGNORE;
                break;
            default:
                okay = false;
                break;
            }

            if (okay) {
                break;
            }
        }""",
        """#elif defined(SDL_PLATFORM_EMSCRIPTEN)
        SDL_LogError(SDL_LOG_CATEGORY_ASSERT, "SDL assertion ignored: %s", message);
        state = SDL_ASSERTION_IGNORE;""",
        "SDL_assert.c Emscripten prompt",
    )

    # 2. Remove alert() / DOM dialog from Emscripten_ShowMessagebox
    video_c = root / "src/video/emscripten/SDL_emscriptenvideo.c"
    vtxt = video_c.read_text(encoding="utf-8")
    start_marker = "static bool Emscripten_ShowMessagebox(const SDL_MessageBoxData *messageboxdata, int *buttonID) {"
    end_marker = "\nVideoBootStrap Emscripten_bootstrap = {"
    s_idx = vtxt.find(start_marker)
    e_idx = vtxt.find(end_marker)
    if s_idx == -1 or e_idx == -1 or e_idx <= s_idx:
        raise SystemExit("expected Emscripten_ShowMessagebox block not found")
    replacement = """static bool Emscripten_ShowMessagebox(const SDL_MessageBoxData *messageboxdata, int *buttonID) {
    (void)messageboxdata;
    if (buttonID) {
        *buttonID = -1;
    }
    return SDL_SetError("Message boxes are disabled in Retrom WebAssembly");
}
"""
    video_c.write_text(vtxt[:s_idx] + replacement + vtxt[e_idx:], encoding="utf-8")

    # 3. Disable worker-unsafe navigator.getGamepads() in SDL_sysjoystick.c
    joy_c = root / "src/joystick/emscripten/SDL_sysjoystick.c"
    jtxt = joy_c.read_text(encoding="utf-8")
    joy_stub = """#include "SDL_internal.h"

#ifdef SDL_JOYSTICK_EMSCRIPTEN

#include "../SDL_sysjoystick.h"

static bool EMSCRIPTEN_JoystickInit(void) { return true; }
static int EMSCRIPTEN_JoystickGetCount(void) { return 0; }
static void EMSCRIPTEN_JoystickDetect(void) {}
static bool EMSCRIPTEN_JoystickIsDevicePresent(Uint16 vendor_id, Uint16 product_id, Uint16 version, const char *name) {
    (void)vendor_id; (void)product_id; (void)version; (void)name;
    return false;
}
static const char *EMSCRIPTEN_JoystickGetDeviceName(int device_index) { (void)device_index; return NULL; }
static const char *EMSCRIPTEN_JoystickGetDevicePath(int device_index) { (void)device_index; return NULL; }
static int EMSCRIPTEN_JoystickGetDeviceSteamVirtualGamepadSlot(int device_index) { (void)device_index; return -1; }
static int EMSCRIPTEN_JoystickGetDevicePlayerIndex(int device_index) { (void)device_index; return -1; }
static void EMSCRIPTEN_JoystickSetDevicePlayerIndex(int device_index, int player_index) { (void)device_index; (void)player_index; }
static SDL_GUID EMSCRIPTEN_JoystickGetDeviceGUID(int device_index) {
    (void)device_index;
    SDL_GUID guid;
    SDL_zero(guid);
    return guid;
}
static SDL_JoystickID EMSCRIPTEN_JoystickGetDeviceInstanceID(int device_index) { (void)device_index; return 0; }
static bool EMSCRIPTEN_JoystickOpen(SDL_Joystick *joystick, int device_index) { (void)joystick; (void)device_index; return false; }
static bool EMSCRIPTEN_JoystickRumble(SDL_Joystick *joystick, Uint16 low_frequency_rumble, Uint16 high_frequency_rumble) {
    (void)joystick; (void)low_frequency_rumble; (void)high_frequency_rumble;
    return SDL_Unsupported();
}
static bool EMSCRIPTEN_JoystickRumbleTriggers(SDL_Joystick *joystick, Uint16 left_rumble, Uint16 right_rumble) {
    (void)joystick; (void)left_rumble; (void)right_rumble;
    return SDL_Unsupported();
}
static bool EMSCRIPTEN_JoystickSetLED(SDL_Joystick *joystick, Uint8 red, Uint8 green, Uint8 blue) {
    (void)joystick; (void)red; (void)green; (void)blue;
    return SDL_Unsupported();
}
static bool EMSCRIPTEN_JoystickSendEffect(SDL_Joystick *joystick, const void *data, int size) {
    (void)joystick; (void)data; (void)size;
    return SDL_Unsupported();
}
static bool EMSCRIPTEN_JoystickSetSensorsEnabled(SDL_Joystick *joystick, bool enabled) {
    (void)joystick; (void)enabled;
    return SDL_Unsupported();
}
static void EMSCRIPTEN_JoystickUpdate(SDL_Joystick *joystick) { (void)joystick; }
static void EMSCRIPTEN_JoystickClose(SDL_Joystick *joystick) { (void)joystick; }
static void EMSCRIPTEN_JoystickQuit(void) {}
static bool EMSCRIPTEN_JoystickGetGamepadMapping(int device_index, SDL_GamepadMapping *out) {
    (void)device_index; (void)out;
    return false;
}

SDL_JoystickDriver SDL_EMSCRIPTEN_JoystickDriver = {
    EMSCRIPTEN_JoystickInit,
    EMSCRIPTEN_JoystickGetCount,
    EMSCRIPTEN_JoystickDetect,
    EMSCRIPTEN_JoystickIsDevicePresent,
    EMSCRIPTEN_JoystickGetDeviceName,
    EMSCRIPTEN_JoystickGetDevicePath,
    EMSCRIPTEN_JoystickGetDeviceSteamVirtualGamepadSlot,
    EMSCRIPTEN_JoystickGetDevicePlayerIndex,
    EMSCRIPTEN_JoystickSetDevicePlayerIndex,
    EMSCRIPTEN_JoystickGetDeviceGUID,
    EMSCRIPTEN_JoystickGetDeviceInstanceID,
    EMSCRIPTEN_JoystickOpen,
    EMSCRIPTEN_JoystickRumble,
    EMSCRIPTEN_JoystickRumbleTriggers,
    EMSCRIPTEN_JoystickSetLED,
    EMSCRIPTEN_JoystickSendEffect,
    EMSCRIPTEN_JoystickSetSensorsEnabled,
    EMSCRIPTEN_JoystickUpdate,
    EMSCRIPTEN_JoystickClose,
    EMSCRIPTEN_JoystickQuit,
    EMSCRIPTEN_JoystickGetGamepadMapping
};

#endif // SDL_JOYSTICK_EMSCRIPTEN
"""
    if "SDL_EMSCRIPTEN_JoystickDriver" not in jtxt:
        raise SystemExit("expected SDL_EMSCRIPTEN_JoystickDriver in SDL_sysjoystick.c")
    joy_c.write_text(joy_stub, encoding="utf-8")

    # 4. Guard legacy JS FS.rmdir in Emscripten_unset_drag_event_callbacks for WasmFS builds
    patch_once(
        root / "src/video/emscripten/SDL_emscriptenevents.c",
        """            function recursive_remove(dirpath) {
                FS.readdir(dirpath).forEach((filename) => {
                    const p = `${dirpath}/${filename}`;
                    const p_s = FS.stat(p);
                    if (FS.isFile(p_s.mode)) {
                        FS.unlink(p);
                    } else if (FS.isDir(p)) {
                        recursive_remove(p);
                    }
                });
                FS.rmdir(dirpath);
            }("/tmp/filedrop");

            FS.rmdir("/tmp/filedrop");""",
        """            if (typeof FS !== "undefined" && typeof FS.rmdir === "function") {
                try { FS.rmdir("/tmp/filedrop"); } catch (e) {}
            }""",
        "SDL_emscriptenevents.c WasmFS FS.rmdir guard",
    )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
