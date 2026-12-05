/**
 * Copyright (c) 2006-2026 LOVE Development Team
 *
 * This software is provided 'as-is', without any express or implied
 * warranty.  In no event will the authors be held liable for any damages
 * arising from the use of this software.
 *
 * Permission is granted to anyone to use this software for any purpose,
 * including commercial applications, and to alter it and redistribute it
 * freely, subject to the following restrictions:
 *
 * 1. The origin of this software must not be misrepresented; you must not
 *    claim that you wrote the original software. If you use this software
 *    in a product, an acknowledgment in the product documentation would be
 *    appreciated but is not required.
 * 2. Altered source versions must be plainly marked as such, and must not be
 *    misrepresented as being the original software.
 * 3. This notice may not be removed or altered from any source distribution.
 **/

#include "common/config.h"
#include "JoystickModule.h"
#include "Joystick.h"

// SDL
#include <SDL3/SDL.h>

// C++
#include <sstream>
#include <algorithm>

// C
#include <cstdlib>
#include <cmath>
#include <cstring>

#ifdef LOVE_EMSCRIPTEN
#include "event/Event.h"
#endif

namespace love
{
namespace joystick
{
namespace sdl
{

#ifdef LOVE_EMSCRIPTEN
namespace
{

static const char *kRetromGamepadGUID = "03000000de2800000011000000010000";
static const char *kRetromGamepadMappingBase =
	"03000000de2800000011000000010000,Retrom Standard Gamepad,"
	"a:b0,b:b1,x:b2,y:b3,back:b4,guide:b5,start:b6,"
	"leftstick:b7,rightstick:b8,leftshoulder:b9,rightshoulder:b10,"
	"dpup:b11,dpdown:b12,dpleft:b13,dpright:b14,"
	"leftx:a0,lefty:a1,rightx:a2,righty:a3,lefttrigger:a4,righttrigger:a5,";

class RetromVirtualJoystick final : public love::joystick::Joystick
{
public:
	explicit RetromVirtualJoystick(int slot)
		: slot_(slot)
		, instanceId_(1000 + slot)
		, playerIndex_(slot)
		, connected_(false)
		, buttonsMask_(0)
		, axes_{0.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}
	{
	}

	void applySnapshot(const RetromGamepadSnapshot &snap)
	{
		connected_ = snap.connected;
		if (connected_)
		{
			buttonsMask_ = snap.buttons_mask & 0x7FFFu;
			axes_[0] = snap.lx;
			axes_[1] = snap.ly;
			axes_[2] = snap.rx;
			axes_[3] = snap.ry;
			axes_[4] = snap.lt;
			axes_[5] = snap.rt;
		}
		else
		{
			buttonsMask_ = 0u;
			for (int i = 0; i < 6; ++i)
				axes_[i] = 0.0f;
		}
	}

	bool open(int64) override { return false; }

	void close() override
	{
		connected_ = false;
		buttonsMask_ = 0u;
		for (int i = 0; i < 6; ++i)
			axes_[i] = 0.0f;
	}

	bool isConnected() const override { return connected_; }
	const char *getName() const override { return "Retrom Standard Gamepad"; }
	JoystickType getJoystickType() const override { return JOYSTICK_TYPE_GAMEPAD; }

	int getAxisCount() const override { return connected_ ? 6 : 0; }
	int getButtonCount() const override { return connected_ ? 15 : 0; }
	int getHatCount() const override { return 0; }

	float getAxis(int axisindex) const override
	{
		if (!connected_ || axisindex < 0 || axisindex >= 6)
			return 0.0f;
		return axes_[axisindex];
	}

	std::vector<float> getAxes() const override
	{
		if (!connected_)
			return {};
		return std::vector<float>(axes_, axes_ + 6);
	}

	Hat getHat(int) const override { return HAT_INVALID; }

	bool isDown(const std::vector<int> &buttonlist) const override
	{
		if (!connected_)
			return false;
		for (int btn : buttonlist)
		{
			if (btn >= 0 && btn < 15 && (buttonsMask_ & (1u << btn)) != 0u)
				return true;
		}
		return false;
	}

	void setPlayerIndex(int index) override { playerIndex_ = index; }
	int getPlayerIndex() const override { return connected_ ? playerIndex_ : -1; }

	bool openGamepad(int64) override { return true; }
	bool isGamepad() const override { return true; }
	GamepadType getGamepadType() const override { return GAMEPAD_TYPE_VIRTUAL; }

	float getGamepadAxis(GamepadAxis axis) const override
	{
		if (!connected_)
			return 0.0f;
		int idx = static_cast<int>(axis) - static_cast<int>(GAMEPAD_AXIS_LEFTX);
		if (idx < 0 || idx >= 6)
			return 0.0f;
		return axes_[idx];
	}

	bool isGamepadDown(const std::vector<GamepadButton> &blist) const override
	{
		if (!connected_)
			return false;
		for (GamepadButton btn : blist)
		{
			int bit = static_cast<int>(btn) - static_cast<int>(GAMEPAD_BUTTON_A);
			if (bit >= 0 && bit < 15 && (buttonsMask_ & (1u << bit)) != 0u)
				return true;
		}
		return false;
	}

	JoystickInput getGamepadMapping(const GamepadInput &input) const override
	{
		JoystickInput out;
		out.type = INPUT_TYPE_MAX_ENUM;
		if (input.type == INPUT_TYPE_BUTTON)
		{
			int bit = static_cast<int>(input.button) - static_cast<int>(GAMEPAD_BUTTON_A);
			if (bit >= 0 && bit < 15)
			{
				out.type = INPUT_TYPE_BUTTON;
				out.button = bit;
			}
		}
		else if (input.type == INPUT_TYPE_AXIS)
		{
			int idx = static_cast<int>(input.axis) - static_cast<int>(GAMEPAD_AXIS_LEFTX);
			if (idx >= 0 && idx < 6)
			{
				out.type = INPUT_TYPE_AXIS;
				out.axis = idx;
			}
		}
		return out;
	}

	std::string getGamepadMappingString() const override
	{
		SDL_GUID sdlguid = SDL_StringToGUID(kRetromGamepadGUID);
		char *sdlmapping = SDL_GetGamepadMappingForGUID(sdlguid);
		std::string mapping;
		if (sdlmapping != nullptr)
		{
			mapping = sdlmapping;
			SDL_free(sdlmapping);
		}
		else
		{
			mapping = kRetromGamepadMappingBase;
		}
		if (!mapping.empty() && mapping.back() != ',')
			mapping += ",";
		if (mapping.find("platform:") == std::string::npos)
			mapping += "platform:" + std::string(SDL_GetPlatform());
		return mapping;
	}

	void *getHandle() const override
	{
		return reinterpret_cast<void *>(static_cast<uintptr_t>(instanceId_));
	}

	std::string getGUID() const override { return kRetromGamepadGUID; }
	int getInstanceID() const override { return instanceId_; }
	int getID() const override { return slot_; }

	void getDeviceInfo(int &vendorID, int &productID, int &productVersion) const override
	{
		vendorID = 0x28DE;
		productID = 0x1100 + slot_;
		productVersion = 1;
	}

	bool isVibrationSupported() override { return false; }
	bool setVibration(float, float, float) override { return false; }
	bool setVibration() override { return false; }
	void getVibration(float &left, float &right) override { left = 0.0f; right = 0.0f; }

	bool hasSensor(Sensor::SensorType) const override { return false; }
	bool isSensorEnabled(Sensor::SensorType) const override { return false; }
	void setSensorEnabled(Sensor::SensorType, bool) override {}
	std::vector<float> getSensorData(Sensor::SensorType) const override { return {}; }
	PowerType getPowerInfo(int &batteryPercent) const override { batteryPercent = -1; return POWER_UNKNOWN; }
	ConnectionType getConnectionState() const override { return connected_ ? CONNECTION_WIRED : CONNECTION_UNKNOWN; }

private:
	int slot_;
	int instanceId_;
	int playerIndex_;
	bool connected_;
	uint32_t buttonsMask_;
	float axes_[6];
};

static inline float snapshotAxis(const RetromGamepadSnapshot &s, int idx)
{
	switch (idx)
	{
	case 0: return s.lx;
	case 1: return s.ly;
	case 2: return s.rx;
	case 3: return s.ry;
	case 4: return s.lt;
	case 5: return s.rt;
	default: return 0.0f;
	}
}

} // namespace
#endif // LOVE_EMSCRIPTEN

JoystickModule::JoystickModule()
	: love::joystick::JoystickModule("love.joystick.sdl")
{
	if (!SDL_InitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD))
		throw love::Exception("Could not initialize SDL joystick subsystem (%s)", SDL_GetError());

#ifdef LOVE_EMSCRIPTEN
	SDL_AddGamepadMapping(kRetromGamepadMappingBase);
	for (int i = 0; i < RETROM_MAX_GAMEPADS; ++i)
	{
		auto *stick = new RetromVirtualJoystick(i);
		retromSlots[i] = stick;
		joysticks.push_back(stick);
		retromPrev[i] = RetromGamepadSnapshot{};
	}
	syncRetromGamepads(nullptr);
#else
	// Initialize any joysticks which are already connected.
	int count = 0;
	SDL_JoystickID *sticks = SDL_GetJoysticks(&count);
	for (int i = 0; i < count; i++)
		addJoystick((int64)sticks[i]);
	SDL_free(sticks);
#endif

	// Start joystick event watching. Joysticks are automatically added and
	// removed via love.event.
	SDL_SetJoystickEventsEnabled(true);
	SDL_SetGamepadEventsEnabled(true);
}

JoystickModule::~JoystickModule()
{
	// Close any open Joysticks.
	for (auto stick : joysticks)
	{
		stick->close();
		stick->release();
	}

	SDL_QuitSubSystem(SDL_INIT_JOYSTICK | SDL_INIT_GAMEPAD);
}

love::joystick::Joystick *JoystickModule::getJoystick(int joyindex)
{
	if (joyindex < 0 || (size_t) joyindex >= activeSticks.size())
		return nullptr;

	return activeSticks[joyindex];
}

int JoystickModule::getIndex(const love::joystick::Joystick *joystick)
{
	for (int i = 0; i < (int) activeSticks.size(); i++)
	{
		if (activeSticks[i] == joystick)
			return i;
	}

	// Joystick is not connected.
	return -1;
}

int JoystickModule::getJoystickCount() const
{
	return (int) activeSticks.size();
}

void JoystickModule::setBackgroundEvents(bool enable)
{
	SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, enable ? "1" : "0");
}

bool JoystickModule::hasBackgroundEvents() const
{
	return SDL_GetHintBoolean(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, false);
}

love::joystick::Joystick *JoystickModule::getJoystickFromID(int instanceid)
{
	for (auto stick : activeSticks)
	{
		if (stick->getInstanceID() == instanceid)
			return stick;
	}

	return nullptr;
}

love::joystick::Joystick *JoystickModule::addJoystick(int64 deviceid)
{
#ifdef LOVE_EMSCRIPTEN
	LOVE_UNUSED(deviceid);
	return nullptr;
#endif

	if (deviceid == 0)
		return nullptr;

	std::string guidstr = getDeviceGUID(deviceid);
	joystick::Joystick *joystick = 0;
	bool reused = false;

	for (auto stick : joysticks)
	{
		// Try to re-use a disconnected Joystick with the same GUID.
		if (!stick->isConnected() && stick->getGUID() == guidstr)
		{
			joystick = stick;
			reused = true;
			break;
		}
	}

	if (!joystick)
	{
		joystick = new Joystick((int) joysticks.size());
		joysticks.push_back(joystick);
	}

	// Make sure the Joystick object isn't in the active list already.
	removeJoystick(joystick);

	if (!joystick->open(deviceid))
		return nullptr;

	// Make sure multiple instances of the same physical joystick aren't added
	// to the active list.
	for (auto activestick : activeSticks)
	{
		if (joystick->getHandle() == activestick->getHandle())
		{
			joystick->close();

			// If we just created the stick, remove it since it's a duplicate.
			if (!reused)
			{
				joysticks.remove(joystick);
				joystick->release();
			}

			return activestick;
		}
	}

	if (joystick->isGamepad())
		recentGamepadGUIDs[joystick->getGUID()] = true;

	activeSticks.push_back(joystick);
	return joystick;
}

void JoystickModule::removeJoystick(love::joystick::Joystick *joystick)
{
	if (!joystick)
		return;

	// Close the Joystick and remove it from the active joystick list.
	auto it = std::find(activeSticks.begin(), activeSticks.end(), joystick);
	if (it != activeSticks.end())
	{
		(*it)->close();
		activeSticks.erase(it);
	}
}

#ifdef LOVE_EMSCRIPTEN
void JoystickModule::syncRetromGamepads(std::vector<love::event::Message *> *outMessages)
{
	RetromGamepadSnapshot snapshots[RETROM_MAX_GAMEPADS] = {};
	bool dirty = retrom_poll_gamepad_snapshots(snapshots);
	if (!dirty && outMessages != nullptr)
		return;

	love::Type *joysticktype = &love::joystick::Joystick::type;

	auto emitButton = [&](love::joystick::Joystick *stick, int bit, bool pressed) {
		if (!outMessages)
			return;
		{
			std::vector<Variant> vargs;
			vargs.reserve(2);
			vargs.emplace_back(joysticktype, stick);
			vargs.emplace_back((double)(bit + 1));
			outMessages->push_back(new love::event::Message(
				pressed ? "joystickpressed" : "joystickreleased", vargs));
		}
		auto padbutton = static_cast<love::joystick::Joystick::GamepadButton>(
			love::joystick::Joystick::GAMEPAD_BUTTON_A + bit);
		const char *txt = nullptr;
		if (love::joystick::Joystick::getConstant(padbutton, txt))
		{
			std::vector<Variant> vargs;
			vargs.reserve(2);
			vargs.emplace_back(joysticktype, stick);
			vargs.emplace_back(txt, std::strlen(txt));
			outMessages->push_back(new love::event::Message(
				pressed ? "gamepadpressed" : "gamepadreleased", vargs));
		}
	};

	auto emitAxis = [&](love::joystick::Joystick *stick, int axisIdx, float value) {
		if (!outMessages)
			return;
		{
			std::vector<Variant> vargs;
			vargs.reserve(3);
			vargs.emplace_back(joysticktype, stick);
			vargs.emplace_back((double)(axisIdx + 1));
			vargs.emplace_back((double) value);
			outMessages->push_back(new love::event::Message("joystickaxis", vargs));
		}
		auto padaxis = static_cast<love::joystick::Joystick::GamepadAxis>(
			love::joystick::Joystick::GAMEPAD_AXIS_LEFTX + axisIdx);
		const char *txt = nullptr;
		if (love::joystick::Joystick::getConstant(padaxis, txt))
		{
			std::vector<Variant> vargs;
			vargs.reserve(3);
			vargs.emplace_back(joysticktype, stick);
			vargs.emplace_back(txt, std::strlen(txt));
			vargs.emplace_back((double) value);
			outMessages->push_back(new love::event::Message("gamepadaxis", vargs));
		}
	};

	for (int i = 0; i < RETROM_MAX_GAMEPADS; ++i)
	{
		auto *stick = static_cast<RetromVirtualJoystick *>(retromSlots[i]);
		if (!stick)
			continue;

		const RetromGamepadSnapshot prev = retromPrev[i];
		const RetromGamepadSnapshot cur = snapshots[i];

		if (!prev.connected && cur.connected)
		{
			RetromGamepadSnapshot zeroed{};
			zeroed.connected = true;
			stick->applySnapshot(zeroed);
			if (std::find(activeSticks.begin(), activeSticks.end(), stick) == activeSticks.end())
				activeSticks.push_back(stick);
			recentGamepadGUIDs[stick->getGUID()] = true;

			if (outMessages)
			{
				std::vector<Variant> vargs;
				vargs.emplace_back(joysticktype, stick);
				outMessages->push_back(new love::event::Message("joystickadded", vargs));
			}

			stick->applySnapshot(cur);
			for (int b = 0; b < 15; ++b)
			{
				if ((cur.buttons_mask & (1u << b)) != 0u)
					emitButton(stick, b, true);
			}
			for (int a = 0; a < 6; ++a)
			{
				float v = snapshotAxis(cur, a);
				if (std::fabs(v) > 1e-4f)
					emitAxis(stick, a, v);
			}
		}
		else if (prev.connected && cur.connected)
		{
			stick->applySnapshot(cur);

			uint32_t diff = prev.buttons_mask ^ cur.buttons_mask;
			if (diff != 0u)
			{
				for (int b = 0; b < 15; ++b)
				{
					if ((diff & (1u << b)) != 0u)
						emitButton(stick, b, (cur.buttons_mask & (1u << b)) != 0u);
				}
			}
			for (int a = 0; a < 6; ++a)
			{
				float pv = snapshotAxis(prev, a);
				float cv = snapshotAxis(cur, a);
				if (std::fabs(cv - pv) > 1e-4f)
					emitAxis(stick, a, cv);
			}
		}
		else if (prev.connected && !cur.connected)
		{
			RetromGamepadSnapshot zeroed{};
			zeroed.connected = true;
			stick->applySnapshot(zeroed);
			for (int b = 0; b < 15; ++b)
			{
				if ((prev.buttons_mask & (1u << b)) != 0u)
					emitButton(stick, b, false);
			}
			for (int a = 0; a < 6; ++a)
			{
				if (std::fabs(snapshotAxis(prev, a)) > 1e-4f)
					emitAxis(stick, a, 0.0f);
			}

			removeJoystick(stick);
			if (outMessages)
			{
				std::vector<Variant> vargs;
				vargs.emplace_back(joysticktype, stick);
				outMessages->push_back(new love::event::Message("joystickremoved", vargs));
			}
		}

		retromPrev[i] = cur;
	}
}
#endif

bool JoystickModule::setGamepadMapping(const std::string &guid, Joystick::GamepadInput gpinput, Joystick::JoystickInput joyinput)
{
	// All SDL joystick GUID strings are 32 characters.
	if (guid.length() != 32)
		throw love::Exception("Invalid joystick GUID: %s", guid.c_str());

	SDL_GUID sdlguid = SDL_StringToGUID(guid.c_str());
	std::string mapstr;

	char *sdlmapstr = SDL_GetGamepadMappingForGUID(sdlguid);
	if (sdlmapstr)
	{
		mapstr = sdlmapstr;
		SDL_free(sdlmapstr);
	}
	else
	{
		std::string name = "Controller";

		for (love::joystick::Joystick *stick : joysticks)
		{
			if (stick->getGUID() == guid)
			{
				name = stick->getName();
				break;
			}
		}

		mapstr = guid + "," + name + ",";
	}

	std::stringstream joyinputstream;
	Uint8 sdlhat;

	// We can't have negative int values in the bind string.
	switch (joyinput.type)
	{
	case Joystick::INPUT_TYPE_AXIS:
		if (joyinput.axis >= 0)
			joyinputstream << "a" << joyinput.axis;
		break;
	case Joystick::INPUT_TYPE_BUTTON:
		if (joyinput.button >= 0)
			joyinputstream << "b" << joyinput.button;
		break;
	case Joystick::INPUT_TYPE_HAT:
		if (joyinput.hat.index >= 0 && Joystick::getConstant(joyinput.hat.value, sdlhat))
			joyinputstream << "h" << joyinput.hat.index << "." << int(sdlhat);
		break;
	default:
		break;
	}

	std::string joyinputstr = joyinputstream.str();

	if (joyinputstr.length() == 0)
		throw love::Exception("Invalid joystick input value.");

	// SDL's name for the gamepad input value, e.g. "guide".
	std::string gpinputname = stringFromGamepadInput(gpinput);

	// We should remove any existing joystick bind for this gamepad buttton/axis
	// so SDL's parser doesn't get mixed up.
	removeBindFromMapString(mapstr, joyinputstr);

	// The string we'll be adding to the mapping string, e.g. "guide:b10,"
	std::string insertstr = gpinputname + ":" + joyinputstr + ",";

	// We should replace any existing gamepad bind.
	size_t findpos = mapstr.find("," + gpinputname + ":");
	if (findpos != std::string::npos)
	{
		// The bind string ends at the next comma, or the end of the string.
		size_t endpos = mapstr.find_first_of(',', findpos + 1);
		if (endpos == std::string::npos)
			endpos = mapstr.length() - 1;

		mapstr.replace(findpos + 1, endpos - findpos, insertstr);
	}
	else
	{
		// Just append to the end (or before the platform section if that exists),
		// if we don't need to replace anything.
		size_t platformpos = mapstr.find("platform:");
		if (platformpos != std::string::npos)
			mapstr.insert(platformpos, insertstr);
		else
			mapstr += insertstr;
	}

	// 1 == added, 0 == updated, -1 == error.
	int status = SDL_AddGamepadMapping(mapstr.c_str());

	if (status != -1)
		recentGamepadGUIDs[guid] = true;

	// FIXME: massive hack until missing APIs are added to SDL 2:
	// https://bugzilla.libsdl.org/show_bug.cgi?id=1975
	if (status == 1)
		checkGamepads(guid);

	return status >= 0;
}

std::string JoystickModule::stringFromGamepadInput(Joystick::GamepadInput gpinput) const
{
	SDL_GamepadAxis sdlaxis;
	SDL_GamepadButton sdlbutton;

	const char *gpinputname = nullptr;

	switch (gpinput.type)
	{
	case Joystick::INPUT_TYPE_AXIS:
		if (Joystick::getConstant(gpinput.axis, sdlaxis))
			gpinputname = SDL_GetGamepadStringForAxis(sdlaxis);
		break;
	case Joystick::INPUT_TYPE_BUTTON:
		if (Joystick::getConstant(gpinput.button, sdlbutton))
			gpinputname = SDL_GetGamepadStringForButton(sdlbutton);
		break;
	default:
		break;
	}

	if (!gpinputname)
		throw love::Exception("Invalid gamepad axis/button.");

	return std::string(gpinputname);
}

void JoystickModule::removeBindFromMapString(std::string &mapstr, const std::string &joybindstr) const
{
	// Find the joystick part of the bind in the string.
	size_t joybindpos = mapstr.find(joybindstr + ",");
	if (joybindpos == std::string::npos)
	{
		joybindpos = mapstr.rfind(joybindstr);
		if (joybindpos != mapstr.length() - joybindstr.length())
			return;
	}

	if (joybindpos == std::string::npos)
		return;

	// Find the start of the entire bind by looking for the separator between
	// the end of one section of the map string and the start of this section.
	size_t bindstart = mapstr.rfind(',', joybindpos);
	if (bindstart != std::string::npos && bindstart < mapstr.length() - 1)
	{
		// The start of the bind is directly after the separator.
		bindstart++;

		size_t bindend = mapstr.find(',', bindstart + 1);
		if (bindend == std::string::npos)
			bindend = mapstr.length() - 1;

		// Replace it with an empty string (remove it.)
		mapstr.replace(bindstart, bindend - bindstart + 1, "");
	}
}

void JoystickModule::checkGamepads(const std::string &guid) const
{
	// FIXME: massive hack until missing APIs are added to SDL 2:
	// https://bugzilla.libsdl.org/show_bug.cgi?id=1975

	// Make sure all connected joysticks of a certain guid that are
	// gamepad-capable are opened as such.
	int count = 0;
	SDL_JoystickID *sdlsticks = SDL_GetJoysticks(&count);
	for (int d_index = 0; d_index < count; d_index++)
	{
		if (!SDL_IsGamepad(sdlsticks[d_index]))
			continue;

		auto sdlid = sdlsticks[d_index];

		if (guid.compare(getDeviceGUID(sdlid)) != 0)
			continue;

		for (auto stick : activeSticks)
		{
			if (guid.compare(stick->getGUID()) != 0)
				continue;

			// Big hack time: open the index as a game controller and compare
			// the underlying joystick handle to the active stick's.
			SDL_Gamepad *controller = SDL_OpenGamepad(sdlid);
			if (controller == nullptr)
				continue;

			// GameController objects are reference-counted in SDL, so we don't want to
			// have a joystick open when trying to re-initialize it
			SDL_Joystick *sdlstick = SDL_GetGamepadJoystick(controller);
			bool open_gamepad = (sdlstick == (SDL_Joystick *) stick->getHandle());
			SDL_CloseGamepad(controller);

			// open as gamepad if necessary
			if (open_gamepad)
				stick->openGamepad(sdlid);
		}
	}
}

std::string JoystickModule::getDeviceGUID(int64 deviceid) const
{
	// SDL_JoystickGetGUIDString uses 32 bytes plus the null terminator.
	char guidstr[33] = {'\0'};

	if (deviceid <= 0)
		return std::string("");

	// SDL's GUIDs identify *classes* of devices, instead of unique devices.
	SDL_GUID guid = SDL_GetJoystickGUIDForID((SDL_JoystickID)deviceid);
	SDL_GUIDToString(guid, guidstr, sizeof(guidstr));

	return std::string(guidstr);
}

void JoystickModule::loadGamepadMappings(const std::string &mappings)
{
	// TODO: We should use SDL_GameControllerAddMappingsFromRW. We're
	// duplicating its functionality for now because it was added after
	// SDL 2.0.0's release, and we want runtime compat with 2.0.0 on Linux...

	std::stringstream ss(mappings);
	std::string mapping;
	bool success = false;

	// The mappings string contains newline-separated mappings.
	while (std::getline(ss, mapping))
	{
		if (mapping.empty())
			continue;

		// Lines starting with "#" are comments.
		if (mapping[0] == '#')
			continue;

		// Strip out and compare any "platform:XYZ," in the mapping.
		size_t pstartpos = mapping.find("platform:");
		if (pstartpos != std::string::npos)
		{
			pstartpos += strlen("platform:");

			size_t pendpos = mapping.find_first_of(',', pstartpos);
			std::string platform = mapping.substr(pstartpos, pendpos - pstartpos);

			if (platform.compare(SDL_GetPlatform()) != 0)
			{
				// Ignore the mapping but still acknowledge that it is one.
				success = true;
				continue;
			}

			pstartpos -= strlen("platform:");
			mapping.erase(pstartpos, pendpos - pstartpos + 1);
		}

		if (SDL_AddGamepadMapping(mapping.c_str()) != -1)
		{
			success = true;
			std::string guid = mapping.substr(0, mapping.find_first_of(','));
			recentGamepadGUIDs[guid] = true;

			// FIXME: massive hack until missing APIs are added to SDL 2:
			// https://bugzilla.libsdl.org/show_bug.cgi?id=1975
			checkGamepads(guid);
		}
	}

	// Don't error when an empty string is given, since saveGamepadMappings can
	// produce an empty string if there are no recently seen gamepads to save.
	if (!success && !mappings.empty())
		throw love::Exception("Invalid gamepad mappings.");
}

std::string JoystickModule::getGamepadMappingString(const std::string &guid) const
{
	SDL_GUID sdlguid = SDL_StringToGUID(guid.c_str());
	char *sdlmapping = SDL_GetGamepadMappingForGUID(sdlguid);
	if (sdlmapping == nullptr)
		return "";

	std::string mapping(sdlmapping);
	SDL_free(sdlmapping);

	// Matches SDL_GameControllerAddMappingsFromRW.
	if (mapping.find_last_of(',') != mapping.length() - 1)
		mapping += ",";

	if (mapping.find("platform:") == std::string::npos)
		mapping += "platform:" + std::string(SDL_GetPlatform());

	return mapping;
}

std::string JoystickModule::saveGamepadMappings()
{
	std::string mappings;

	for (const auto &g : recentGamepadGUIDs)
	{
		SDL_GUID sdlguid = SDL_StringToGUID(g.first.c_str());
		char *sdlmapping = SDL_GetGamepadMappingForGUID(sdlguid);
		if (sdlmapping == nullptr)
			continue;

		std::string mapping = sdlmapping;
		SDL_free(sdlmapping);

		if (mapping.find_last_of(',') != mapping.length() - 1)
			mapping += ",";

		// Matches SDL_GameControllerAddMappingsFromRW.
		if (mapping.find("platform:") == std::string::npos)
			mapping += "platform:" + std::string(SDL_GetPlatform()) + ",";

		mappings += mapping + "\n";
	}

	return mappings;
}

} // sdl
} // joystick
} // love
