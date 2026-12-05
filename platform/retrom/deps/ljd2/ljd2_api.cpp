/*
 * Retrom in-memory C bridge to marsinator358/luajit-decompiler-v2 (MIT).
 * Decompiles LuaJIT 2.0 (\x1bLJ\x01) and 2.1 (\x1bLJ\x02) bytecode buffers
 * into PUC Lua 5.1 compatible source strings without touching the filesystem.
 */

#include "main.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <stdexcept>
#include <string>

void print(const std::string&) {}
void print_progress_bar(const double&, const double&) {}
void erase_progress_bar() {}

void assert(
	const bool& assertion,
	const std::string& message,
	const std::string& filePath,
	const std::string& function,
	const std::string& source,
	const uint32_t& line) {
	if (assertion)
		return;
	(void)function;
	(void)source;
	(void)line;
	throw std::runtime_error(filePath + ": " + message);
}

std::string byte_to_string(const uint8_t& byte) {
	char buf[8];
	std::snprintf(buf, sizeof(buf), "0x%02X", static_cast<unsigned int>(byte));
	return std::string(buf);
}

extern "C" int retrom_ljd2_decompile(
	const unsigned char* in_data,
	size_t in_len,
	const char* name,
	char** out_buf,
	size_t* out_len,
	char* err_buf,
	size_t err_cap) {
	if (out_buf)
		*out_buf = nullptr;
	if (out_len)
		*out_len = 0;
	if (!in_data || in_len < 5 || !out_buf || !out_len) {
		if (err_buf && err_cap > 0)
			std::snprintf(err_buf, err_cap, "invalid LuaJIT bytecode buffer");
		return -1;
	}

	try {
		std::string label = name ? std::string(name) : std::string("chunk");
		Bytecode bytecode(in_data, in_len, label);
		bytecode();
		Ast ast(bytecode, false, false);
		ast();
		Lua lua(bytecode, ast, label, true, false, false);
		lua();
		const std::string& text = lua.output();
		char* copy = static_cast<char*>(std::malloc(text.size() + 1));
		if (!copy) {
			if (err_buf && err_cap > 0)
				std::snprintf(err_buf, err_cap, "out of memory decompiling LuaJIT bytecode");
			return -1;
		}
		if (!text.empty())
			std::memcpy(copy, text.data(), text.size());
		copy[text.size()] = '\0';
		*out_buf = copy;
		*out_len = text.size();
		return 0;
	} catch (const std::exception& ex) {
		if (err_buf && err_cap > 0)
			std::snprintf(err_buf, err_cap, "LuaJIT bytecode decompile failed: %s", ex.what());
		return -1;
	} catch (...) {
		if (err_buf && err_cap > 0)
			std::snprintf(err_buf, err_cap, "LuaJIT bytecode decompile failed");
		return -1;
	}
}
