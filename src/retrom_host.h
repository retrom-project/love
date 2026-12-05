/* Copyright (C) 2026 Retrom Project
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 */

#ifndef LOVE_RETROM_HOST_H
#define LOVE_RETROM_HOST_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum simultaneous W3C Standard Gamepad slots bridged to SDL2 virtual GameControllers. */
#define RETROM_MAX_GAMEPADS 4

/* Exported JS-callable host controls */
void retrom_set_paused(int paused);
void retrom_request_shutdown(void);
uint32_t retrom_get_frame_count(void);
void retrom_set_desktop_size(int width, int height);
void retrom_set_master_volume(float volume);
float retrom_get_master_volume(void);
void retrom_remove_event_listeners(void);
void retrom_remove_event_listeners_sync(void);

/* Exported JS-callable W3C Standard Gamepad state push (1:1 to SDL2 GameController).
 * buttons_mask bits (0..14) match SDL_GameControllerButton 0..14:
 *   0:A 1:B 2:X 3:Y 4:Back 5:Guide 6:Start 7:LStick 8:RStick
 *   9:LShoulder 10:RShoulder 11:DPadUp 12:DPadDown 13:DPadLeft 14:DPadRight
 * lx/ly/rx/ry in [-1, 1], lt/rt in [0, 1].
 */
void retrom_set_gamepad_state(
	int slot,
	int connected,
	uint32_t buttons_mask,
	float lx,
	float ly,
	float rx,
	float ry,
	float lt,
	float rt);
void retrom_release_all_gamepads(void);

/* Exported JS-callable screenshot handoff (RGBA8 top-to-bottom). */
void retrom_host_request_screenshot(void);
int retrom_host_get_screenshot_status(void);
uint8_t *retrom_host_get_screenshot_ptr(void);
int retrom_host_get_screenshot_width(void);
int retrom_host_get_screenshot_height(void);
void retrom_host_free_screenshot(void);

/* Internal C/C++ hooks called by LÖVE modules */
bool retrom_is_paused(void);
bool retrom_is_shutting_down(void);
bool retrom_check_pause_or_shutdown(void);
void retrom_sleep_ms(unsigned int ms);
void retrom_get_desktop_size(int *out_width, int *out_height);
void retrom_notify_size(int width, int height);
void retrom_notify_ready(void);
void retrom_notify_exit(int code);
void retrom_notify_error(const char *message_utf8);
void retrom_on_frame_presented(int width, int height);
void retrom_pace_vsync(int vsync);
typedef struct RetromGamepadSnapshot {
	bool connected;
	uint32_t buttons_mask;
	float lx;
	float ly;
	float rx;
	float ry;
	float lt;
	float rt;
} RetromGamepadSnapshot;

bool retrom_poll_gamepad_snapshots(RetromGamepadSnapshot out[RETROM_MAX_GAMEPADS]);
void retrom_get_gamepad_snapshots(RetromGamepadSnapshot out[RETROM_MAX_GAMEPADS]);
void retrom_cleanup_virtual_gamepads(void);

/* Hook implemented by openal::Audio to immediately re-apply AL_GAIN when host volume changes. */
void retrom_audio_apply_master_volume(void);

#ifdef __cplusplus
}
#endif

#endif /* LOVE_RETROM_HOST_H */
