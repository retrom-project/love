/* Copyright (C) 2026 Retrom Project
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 */

#ifdef __EMSCRIPTEN__

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits.h>
#include <mutex>

#include <GLES3/gl3.h>
#include <SDL.h>
#include <emscripten.h>
#include <emscripten/html5.h>
#include <emscripten/threading.h>

#include "retrom_host.h"
#include "retrom_wasmfs.h"

namespace {

static std::atomic<int32_t> g_host_paused{0};
static std::atomic<int32_t> g_host_shutdown{0};
static std::atomic<uint32_t> g_frame_count{0};
static std::atomic<int32_t> g_desktop_width{1280};
static std::atomic<int32_t> g_desktop_height{720};
static std::atomic<float> g_master_volume{1.0f};
static std::atomic<int32_t> g_last_drawable_w{0};
static std::atomic<int32_t> g_last_drawable_h{0};

/* Screenshot state: 0=idle, 1=requested, 2=ready, -1=failed */
static std::atomic<int32_t> g_screenshot_state{0};
static uint8_t *g_screenshot_rgba = nullptr;
static int g_screenshot_w = 0;
static int g_screenshot_h = 0;

/* Snapshot saved right before entering pause so screenshots succeed while paused. */
static uint8_t *g_pause_rgba = nullptr;
static int g_pause_w = 0;
static int g_pause_h = 0;

struct GamepadDesired {
	bool connected = false;
	uint32_t buttons_mask = 0;
	float lx = 0.0f;
	float ly = 0.0f;
	float rx = 0.0f;
	float ry = 0.0f;
	float lt = 0.0f;
	float rt = 0.0f;
	bool dirty = false;
};

struct GamepadRuntime {
	bool attached = false;
	SDL_JoystickID instance_id = -1;
	SDL_Joystick *joystick = nullptr;
};

static std::mutex g_gamepad_mutex;
static GamepadDesired g_gamepad_desired[RETROM_MAX_GAMEPADS];
static GamepadRuntime g_gamepad_runtime[RETROM_MAX_GAMEPADS];

static inline Sint16 clamp_axis_signed(float v) {
	if (!std::isfinite(v))
		return 0;
	if (v < -1.0f)
		v = -1.0f;
	else if (v > 1.0f)
		v = 1.0f;
	long scaled = std::lround(v * 32767.0f);
	if (scaled < -32768)
		scaled = -32768;
	if (scaled > 32767)
		scaled = 32767;
	return static_cast<Sint16>(scaled);
}

/* SDL2 virtual GameController maps joystick trigger axes [-32768..32767] -> [0..32767]. */
static inline Sint16 clamp_trigger_axis(float v) {
	if (!std::isfinite(v))
		return SDL_JOYSTICK_AXIS_MIN;
	if (v < 0.0f)
		v = 0.0f;
	else if (v > 1.0f)
		v = 1.0f;
	long scaled = std::lround(v * 65535.0f - 32768.0f);
	if (scaled < SDL_JOYSTICK_AXIS_MIN)
		scaled = SDL_JOYSTICK_AXIS_MIN;
	if (scaled > SDL_JOYSTICK_AXIS_MAX)
		scaled = SDL_JOYSTICK_AXIS_MAX;
	return static_cast<Sint16>(scaled);
}

static bool capture_gl_backbuffer(int w, int h, uint8_t **out_rgba, int *out_w, int *out_h) {
	if (w <= 0 || h <= 0)
		return false;

	size_t row_bytes = static_cast<size_t>(w) * 4u;
	size_t total_bytes = row_bytes * static_cast<size_t>(h);
	if (total_bytes == 0 || total_bytes > (64u * 1024u * 1024u))
		return false;

	uint8_t *buf = static_cast<uint8_t *>(std::malloc(total_bytes));
	if (!buf)
		return false;

	GLint prev_read_fbo = 0;
	GLint prev_pack_align = 4;
	GLint prev_pack_row_length = 0;
	GLint prev_pack_skip_pixels = 0;
	GLint prev_pack_skip_rows = 0;
	GLint prev_pack_buffer = 0;

	glGetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &prev_read_fbo);
	glGetIntegerv(GL_PACK_ALIGNMENT, &prev_pack_align);
	glGetIntegerv(GL_PACK_ROW_LENGTH, &prev_pack_row_length);
	glGetIntegerv(GL_PACK_SKIP_PIXELS, &prev_pack_skip_pixels);
	glGetIntegerv(GL_PACK_SKIP_ROWS, &prev_pack_skip_rows);
	glGetIntegerv(GL_PIXEL_PACK_BUFFER_BINDING, &prev_pack_buffer);

	if (prev_read_fbo != 0)
		glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
	if (prev_pack_buffer != 0)
		glBindBuffer(GL_PIXEL_PACK_BUFFER, 0);
	glPixelStorei(GL_PACK_ALIGNMENT, 1);
	glPixelStorei(GL_PACK_ROW_LENGTH, 0);
	glPixelStorei(GL_PACK_SKIP_PIXELS, 0);
	glPixelStorei(GL_PACK_SKIP_ROWS, 0);

	glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, buf);

	glPixelStorei(GL_PACK_ALIGNMENT, prev_pack_align);
	glPixelStorei(GL_PACK_ROW_LENGTH, prev_pack_row_length);
	glPixelStorei(GL_PACK_SKIP_PIXELS, prev_pack_skip_pixels);
	glPixelStorei(GL_PACK_SKIP_ROWS, prev_pack_skip_rows);
	if (prev_pack_buffer != 0)
		glBindBuffer(GL_PIXEL_PACK_BUFFER, static_cast<GLuint>(prev_pack_buffer));
	if (prev_read_fbo != 0)
		glBindFramebuffer(GL_READ_FRAMEBUFFER, static_cast<GLuint>(prev_read_fbo));

	/* Vertical Y-flip in-place so output is top-to-bottom RGBA8. */
	uint8_t *row_tmp = static_cast<uint8_t *>(std::malloc(row_bytes));
	if (row_tmp) {
		for (int y = 0; y < h / 2; ++y) {
			uint8_t *top = buf + static_cast<size_t>(y) * row_bytes;
			uint8_t *bot = buf + static_cast<size_t>(h - 1 - y) * row_bytes;
			std::memcpy(row_tmp, top, row_bytes);
			std::memcpy(top, bot, row_bytes);
			std::memcpy(bot, row_tmp, row_bytes);
		}
		std::free(row_tmp);
	}

	/* Ensure opaque alpha channel on final presentation screenshot. */
	for (size_t i = 3; i < total_bytes; i += 4)
		buf[i] = 255;

	*out_rgba = buf;
	*out_w = w;
	*out_h = h;
	return true;
}

static void free_pause_snapshot() {
	std::free(g_pause_rgba);
	g_pause_rgba = nullptr;
	g_pause_w = 0;
	g_pause_h = 0;
}

static void fulfill_screenshot_from_pause_snapshot() {
	if (g_screenshot_state.load(std::memory_order_acquire) != 1)
		return;

	std::free(g_screenshot_rgba);
	g_screenshot_rgba = nullptr;
	g_screenshot_w = 0;
	g_screenshot_h = 0;

	if (g_pause_rgba && g_pause_w > 0 && g_pause_h > 0) {
		size_t total = static_cast<size_t>(g_pause_w) * static_cast<size_t>(g_pause_h) * 4u;
		uint8_t *copy = static_cast<uint8_t *>(std::malloc(total));
		if (copy) {
			std::memcpy(copy, g_pause_rgba, total);
			g_screenshot_rgba = copy;
			g_screenshot_w = g_pause_w;
			g_screenshot_h = g_pause_h;
			g_screenshot_state.store(2, std::memory_order_release);
			return;
		}
	}

	int w = g_last_drawable_w.load(std::memory_order_acquire);
	int h = g_last_drawable_h.load(std::memory_order_acquire);
	if (w > 0 && h > 0 && capture_gl_backbuffer(w, h, &g_screenshot_rgba, &g_screenshot_w, &g_screenshot_h)) {
		g_screenshot_state.store(2, std::memory_order_release);
	} else {
		g_screenshot_state.store(-1, std::memory_order_release);
	}
}

static int find_device_index_by_instance_id(SDL_JoystickID id) {
	int count = SDL_NumJoysticks();
	for (int i = 0; i < count; ++i) {
		if (SDL_JoystickGetDeviceInstanceID(i) == id)
			return i;
	}
	return -1;
}

} // namespace

extern "C" {

EMSCRIPTEN_KEEPALIVE
void retrom_set_paused(int paused) {
	int32_t next = paused ? 1 : 0;
	g_host_paused.store(next, std::memory_order_release);
	if (next) {
		retrom_release_all_gamepads();
	} else {
		emscripten_futex_wake(reinterpret_cast<volatile void *>(&g_host_paused), INT_MAX);
	}
}

EMSCRIPTEN_KEEPALIVE
void retrom_request_shutdown(void) {
	g_host_shutdown.store(1, std::memory_order_release);
	g_host_paused.store(0, std::memory_order_release);
	emscripten_futex_wake(reinterpret_cast<volatile void *>(&g_host_paused), INT_MAX);
	emscripten_futex_wake(reinterpret_cast<volatile void *>(&g_host_shutdown), INT_MAX);

	retrom_release_all_gamepads();
	retrom_content_abort();

	if (SDL_WasInit(SDL_INIT_EVENTS) != 0) {
		SDL_Event ev;
		std::memset(&ev, 0, sizeof(ev));
		ev.type = SDL_QUIT;
		SDL_PushEvent(&ev);
	}
}

EMSCRIPTEN_KEEPALIVE
uint32_t retrom_get_frame_count(void) {
	return g_frame_count.load(std::memory_order_relaxed);
}

EMSCRIPTEN_KEEPALIVE
void retrom_set_desktop_size(int width, int height) {
	if (width > 0 && height > 0) {
		g_desktop_width.store(width, std::memory_order_release);
		g_desktop_height.store(height, std::memory_order_release);
	}
}

void retrom_get_desktop_size(int *out_width, int *out_height) {
	int w = g_desktop_width.load(std::memory_order_acquire);
	int h = g_desktop_height.load(std::memory_order_acquire);
	if (w <= 0)
		w = 1280;
	if (h <= 0)
		h = 720;
	if (out_width)
		*out_width = w;
	if (out_height)
		*out_height = h;
}

EMSCRIPTEN_KEEPALIVE
void retrom_set_master_volume(float volume) {
	if (!std::isfinite(volume))
		volume = 1.0f;
	if (volume < 0.0f)
		volume = 0.0f;
	else if (volume > 1.0f)
		volume = 1.0f;
	g_master_volume.store(volume, std::memory_order_release);
	retrom_audio_apply_master_volume();
}

float retrom_get_master_volume(void) {
	return g_master_volume.load(std::memory_order_acquire);
}

EMSCRIPTEN_KEEPALIVE
void retrom_remove_event_listeners(void) {
	emscripten_html5_remove_all_event_listeners();
}

EMSCRIPTEN_KEEPALIVE
void retrom_set_gamepad_state(
	int slot,
	int connected,
	uint32_t buttons_mask,
	float lx,
	float ly,
	float rx,
	float ry,
	float lt,
	float rt) {
	if (slot < 0 || slot >= RETROM_MAX_GAMEPADS)
		return;
	std::lock_guard<std::mutex> lock(g_gamepad_mutex);
	GamepadDesired &d = g_gamepad_desired[slot];
	d.connected = (connected != 0);
	d.buttons_mask = d.connected ? (buttons_mask & 0x7FFFu) : 0u;
	d.lx = d.connected ? lx : 0.0f;
	d.ly = d.connected ? ly : 0.0f;
	d.rx = d.connected ? rx : 0.0f;
	d.ry = d.connected ? ry : 0.0f;
	d.lt = d.connected ? lt : 0.0f;
	d.rt = d.connected ? rt : 0.0f;
	d.dirty = true;
}

EMSCRIPTEN_KEEPALIVE
void retrom_release_all_gamepads(void) {
	std::lock_guard<std::mutex> lock(g_gamepad_mutex);
	for (int i = 0; i < RETROM_MAX_GAMEPADS; ++i) {
		GamepadDesired &d = g_gamepad_desired[i];
		if (d.connected) {
			d.buttons_mask = 0u;
			d.lx = 0.0f;
			d.ly = 0.0f;
			d.rx = 0.0f;
			d.ry = 0.0f;
			d.lt = 0.0f;
			d.rt = 0.0f;
			d.dirty = true;
		}
	}
}

void retrom_sync_virtual_gamepads(void) {
	if (SDL_WasInit(SDL_INIT_JOYSTICK) == 0)
		return;

	GamepadDesired snapshot[RETROM_MAX_GAMEPADS];
	bool any_dirty = false;
	{
		std::lock_guard<std::mutex> lock(g_gamepad_mutex);
		for (int i = 0; i < RETROM_MAX_GAMEPADS; ++i) {
			snapshot[i] = g_gamepad_desired[i];
			if (g_gamepad_desired[i].dirty) {
				any_dirty = true;
				g_gamepad_desired[i].dirty = false;
			}
		}
	}

	if (!any_dirty)
		return;

	for (int i = 0; i < RETROM_MAX_GAMEPADS; ++i) {
		const GamepadDesired &d = snapshot[i];
		GamepadRuntime &r = g_gamepad_runtime[i];

		if (d.connected && !r.attached) {
			SDL_VirtualJoystickDesc desc;
			SDL_zero(desc);
			desc.version = SDL_VIRTUAL_JOYSTICK_DESC_VERSION;
			desc.type = SDL_JOYSTICK_TYPE_GAMECONTROLLER;
			desc.naxes = 6;
			desc.nbuttons = 15;
			desc.nhats = 0;
			desc.vendor_id = 0x28DE;
			desc.product_id = static_cast<Uint16>(0x1100 + i);
			desc.button_mask = 0x7FFFu;
			desc.axis_mask =
				(1u << SDL_CONTROLLER_AXIS_LEFTX) |
				(1u << SDL_CONTROLLER_AXIS_LEFTY) |
				(1u << SDL_CONTROLLER_AXIS_RIGHTX) |
				(1u << SDL_CONTROLLER_AXIS_RIGHTY) |
				(1u << SDL_CONTROLLER_AXIS_TRIGGERLEFT) |
				(1u << SDL_CONTROLLER_AXIS_TRIGGERRIGHT);
			desc.name = "Retrom Standard Gamepad";

			int dev_index = SDL_JoystickAttachVirtualEx(&desc);
			if (dev_index >= 0) {
				r.instance_id = SDL_JoystickGetDeviceInstanceID(dev_index);
				r.joystick = SDL_JoystickOpen(dev_index);
				r.attached = (r.joystick != nullptr);
				if (!r.attached) {
					int idx = find_device_index_by_instance_id(r.instance_id);
					if (idx >= 0)
						SDL_JoystickDetachVirtual(idx);
					r.instance_id = -1;
				}
			}
		} else if (!d.connected && r.attached) {
			if (r.joystick) {
				SDL_JoystickClose(r.joystick);
				r.joystick = nullptr;
			}
			int dev_index = find_device_index_by_instance_id(r.instance_id);
			if (dev_index >= 0)
				SDL_JoystickDetachVirtual(dev_index);
			r.instance_id = -1;
			r.attached = false;
		}

		if (r.attached && r.joystick) {
			for (int b = 0; b < 15; ++b) {
				Uint8 val = (d.buttons_mask & (1u << b)) ? 1 : 0;
				SDL_JoystickSetVirtualButton(r.joystick, b, val);
			}
			SDL_JoystickSetVirtualAxis(r.joystick, 0, clamp_axis_signed(d.lx));
			SDL_JoystickSetVirtualAxis(r.joystick, 1, clamp_axis_signed(d.ly));
			SDL_JoystickSetVirtualAxis(r.joystick, 2, clamp_axis_signed(d.rx));
			SDL_JoystickSetVirtualAxis(r.joystick, 3, clamp_axis_signed(d.ry));
			SDL_JoystickSetVirtualAxis(r.joystick, 4, clamp_trigger_axis(d.lt));
			SDL_JoystickSetVirtualAxis(r.joystick, 5, clamp_trigger_axis(d.rt));
		}
	}
}

void retrom_cleanup_virtual_gamepads(void) {
	if (SDL_WasInit(SDL_INIT_JOYSTICK) == 0)
		return;
	for (int i = 0; i < RETROM_MAX_GAMEPADS; ++i) {
		GamepadRuntime &r = g_gamepad_runtime[i];
		if (r.joystick) {
			SDL_JoystickClose(r.joystick);
			r.joystick = nullptr;
		}
		if (r.attached) {
			int dev_index = find_device_index_by_instance_id(r.instance_id);
			if (dev_index >= 0)
				SDL_JoystickDetachVirtual(dev_index);
			r.instance_id = -1;
			r.attached = false;
		}
	}
}

bool retrom_is_paused(void) {
	return g_host_paused.load(std::memory_order_acquire) != 0;
}

bool retrom_is_shutting_down(void) {
	return g_host_shutdown.load(std::memory_order_acquire) != 0;
}

bool retrom_check_pause_or_shutdown(void) {
	if (g_host_shutdown.load(std::memory_order_acquire) != 0)
		return true;

	while (g_host_paused.load(std::memory_order_acquire) != 0 &&
	       g_host_shutdown.load(std::memory_order_acquire) == 0) {
		fulfill_screenshot_from_pause_snapshot();
		emscripten_futex_wait(reinterpret_cast<volatile void *>(&g_host_paused), 1, 25.0);
	}

	if (g_pause_rgba != nullptr) {
		free_pause_snapshot();
	}

	return g_host_shutdown.load(std::memory_order_acquire) != 0;
}

void retrom_sleep_ms(unsigned int ms) {
	if (ms == 0) {
		retrom_check_pause_or_shutdown();
		return;
	}
	unsigned int remaining = ms;
	while (remaining > 0) {
		if (retrom_check_pause_or_shutdown())
			return;
		unsigned int slice = remaining > 16u ? 16u : remaining;
		SDL_Delay(slice);
		remaining -= slice;
	}
}

void retrom_notify_size(int width, int height) {
	if (width > 0 && height > 0) {
		g_last_drawable_w.store(width, std::memory_order_release);
		g_last_drawable_h.store(height, std::memory_order_release);
	}
	MAIN_THREAD_ASYNC_EM_ASM({
		if (Module.shell && Module.shell.on_size) {
			Module.shell.on_size($0, $1);
		}
	}, width, height);
}

void retrom_notify_ready(void) {
	MAIN_THREAD_ASYNC_EM_ASM({
		if (Module.shell && Module.shell.on_ready) {
			Module.shell.on_ready();
		}
	});
}

void retrom_notify_exit(int code) {
	retrom_cleanup_virtual_gamepads();
	free_pause_snapshot();
	retrom_save_flush_all();
	MAIN_THREAD_EM_ASM({
		if (typeof _retrom_remove_event_listeners === "function") {
			_retrom_remove_event_listeners();
		}
		if (Module.shell && Module.shell.on_exit) {
			Module.shell.on_exit($0);
		}
	}, code);
}

void retrom_notify_error(const char *message_utf8) {
	retrom_cleanup_virtual_gamepads();
	free_pause_snapshot();
	retrom_save_flush_all();
	char *msg_copy = strdup(message_utf8 ? message_utf8 : "love runtime error");
	if (!msg_copy)
		return;
	MAIN_THREAD_EM_ASM({
		const msg = UTF8ToString($0);
		_free($0);
		if (typeof _retrom_remove_event_listeners === "function") {
			_retrom_remove_event_listeners();
		}
		if (Module.shell && Module.shell.on_error) {
			Module.shell.on_error(msg);
		}
	}, msg_copy);
}

void retrom_pace_vsync(int vsync) {
	if (vsync <= 0)
		return;
	static double next_frame_ms = 0.0;
	double now = emscripten_get_now();
	if (next_frame_ms <= 0.0 || now - next_frame_ms > 100.0) {
		next_frame_ms = now;
	}
	next_frame_ms += (1000.0 / 60.0) * static_cast<double>(vsync);
	double wait_ms = next_frame_ms - now;
	if (wait_ms > 0.5 && wait_ms < 100.0 &&
	    g_host_shutdown.load(std::memory_order_acquire) == 0 &&
	    g_host_paused.load(std::memory_order_acquire) == 0) {
		emscripten_futex_wait(reinterpret_cast<volatile void *>(&g_host_shutdown), 0, wait_ms);
	}
}

void retrom_on_frame_presented(int width, int height) {
	if (width > 0 && height > 0) {
		g_last_drawable_w.store(width, std::memory_order_release);
		g_last_drawable_h.store(height, std::memory_order_release);
	} else {
		width = g_last_drawable_w.load(std::memory_order_acquire);
		height = g_last_drawable_h.load(std::memory_order_acquire);
	}

	uint32_t next = g_frame_count.fetch_add(1, std::memory_order_relaxed) + 1;
	if (next == 1) {
		retrom_notify_ready();
	}

	bool want_shot = (g_screenshot_state.load(std::memory_order_acquire) == 1);
	bool entering_pause = (g_host_paused.load(std::memory_order_acquire) != 0);

	if (want_shot) {
		std::free(g_screenshot_rgba);
		g_screenshot_rgba = nullptr;
		g_screenshot_w = 0;
		g_screenshot_h = 0;
		if (capture_gl_backbuffer(width, height, &g_screenshot_rgba, &g_screenshot_w, &g_screenshot_h)) {
			g_screenshot_state.store(2, std::memory_order_release);
		} else {
			g_screenshot_state.store(-1, std::memory_order_release);
		}
	}

	if (entering_pause) {
		free_pause_snapshot();
		if (g_screenshot_state.load(std::memory_order_acquire) == 2 && g_screenshot_rgba &&
		    g_screenshot_w > 0 && g_screenshot_h > 0) {
			size_t total = static_cast<size_t>(g_screenshot_w) * static_cast<size_t>(g_screenshot_h) * 4u;
			g_pause_rgba = static_cast<uint8_t *>(std::malloc(total));
			if (g_pause_rgba) {
				std::memcpy(g_pause_rgba, g_screenshot_rgba, total);
				g_pause_w = g_screenshot_w;
				g_pause_h = g_screenshot_h;
			}
		} else {
			capture_gl_backbuffer(width, height, &g_pause_rgba, &g_pause_w, &g_pause_h);
		}
	}
}

EMSCRIPTEN_KEEPALIVE
void retrom_host_request_screenshot(void) {
	g_screenshot_state.store(1, std::memory_order_release);
}

EMSCRIPTEN_KEEPALIVE
int retrom_host_get_screenshot_status(void) {
	return static_cast<int>(g_screenshot_state.load(std::memory_order_acquire));
}

EMSCRIPTEN_KEEPALIVE
uint8_t *retrom_host_get_screenshot_ptr(void) {
	return g_screenshot_rgba;
}

EMSCRIPTEN_KEEPALIVE
int retrom_host_get_screenshot_width(void) {
	return g_screenshot_w;
}

EMSCRIPTEN_KEEPALIVE
int retrom_host_get_screenshot_height(void) {
	return g_screenshot_h;
}

EMSCRIPTEN_KEEPALIVE
void retrom_host_free_screenshot(void) {
	if (g_screenshot_state.load(std::memory_order_acquire) != 1) {
		std::free(g_screenshot_rgba);
		g_screenshot_rgba = nullptr;
		g_screenshot_w = 0;
		g_screenshot_h = 0;
		g_screenshot_state.store(0, std::memory_order_release);
	}
}

/* Override SDL2's SDL_assert.c so Emscripten's stock libSDL2.a never pulls in
 * SDL_PromptAssertion (which invokes native window.prompt()). */
static SDL_assert_state SDLCALL retrom_default_assertion_handler(const SDL_assert_data *data, void *userdata) {
	(void)userdata;
	if (data) {
		SDL_LogError(SDL_LOG_CATEGORY_ASSERT, "SDL assertion ignored: %s (%s:%d %s)",
		             data->condition ? data->condition : "",
		             data->filename ? data->filename : "",
		             data->linenum,
		             data->function ? data->function : "");
	}
	return SDL_ASSERTION_IGNORE;
}

static SDL_AssertionHandler g_retrom_assert_handler = retrom_default_assertion_handler;
static void *g_retrom_assert_userdata = nullptr;

SDL_assert_state SDL_ReportAssertion(SDL_assert_data *data, const char *func, const char *file, int line) {
	if (data) {
		if (!data->function) data->function = func;
		if (!data->filename) data->filename = file;
		if (!data->linenum) data->linenum = line;
		data->trigger_count++;
		if (data->always_ignore)
			return SDL_ASSERTION_ALWAYS_IGNORE;
	}
	return g_retrom_assert_handler(data, g_retrom_assert_userdata);
}

void SDL_AssertionsQuit(void) {
}

void SDL_SetAssertionHandler(SDL_AssertionHandler handler, void *userdata) {
	g_retrom_assert_handler = handler ? handler : retrom_default_assertion_handler;
	g_retrom_assert_userdata = handler ? userdata : nullptr;
}

SDL_AssertionHandler SDL_GetDefaultAssertionHandler(void) {
	return retrom_default_assertion_handler;
}

SDL_AssertionHandler SDL_GetAssertionHandler(void **userdata) {
	if (userdata)
		*userdata = g_retrom_assert_userdata;
	return g_retrom_assert_handler;
}

const SDL_assert_data *SDL_GetAssertionReport(void) {
	return nullptr;
}

void SDL_ResetAssertionReport(void) {
}

} // extern "C"

#endif /* __EMSCRIPTEN__ */
