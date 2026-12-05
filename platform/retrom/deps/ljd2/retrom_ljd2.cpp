/* Copyright (C) 2026 Retrom Project
 *
 * Pure in-memory C++20 runtime bridge for marsinator358/luajit-decompiler-v2 (MIT).
 */

#include "retrom_ljd2.h"
#include "main.h"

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
    const std::string&,
    const std::string&,
    const uint32_t&) {
  if (!assertion) {
    throw std::runtime_error(filePath.empty() ? message : (filePath + ": " + message));
  }
}

std::string byte_to_string(const uint8_t& byte) {
  char buf[8];
  std::snprintf(buf, sizeof(buf), "0x%02X", static_cast<unsigned>(byte));
  return std::string(buf);
}

static void write_error(char* err_buf, size_t err_cap, const char* msg) {
  if (!err_buf || err_cap == 0) {
    return;
  }
  if (!msg) {
    msg = "LuaJIT bytecode decompilation failed";
  }
  size_t n = std::strlen(msg);
  if (n >= err_cap) {
    n = err_cap - 1;
  }
  std::memcpy(err_buf, msg, n);
  err_buf[n] = '\0';
}

extern "C" int retrom_decompile_luajit_bytecode(
    const uint8_t* data,
    size_t size,
    const char* chunkname,
    char** out_buf,
    size_t* out_len,
    char* err_buf,
    size_t err_cap) {
  if (!data || size < 4 || !out_buf || !out_len) {
    write_error(err_buf, err_cap, "invalid LuaJIT bytecode buffer");
    return -1;
  }
  *out_buf = nullptr;
  *out_len = 0;

  try {
    std::string label = chunkname ? std::string(chunkname) : std::string("<luajit>");
    Bytecode bytecode(data, size, label);
    bytecode();
    Ast ast(bytecode, false, false);
    ast();
    Lua lua(bytecode, ast, label, true, false, false);
    lua();

    std::string result = lua.take_output();
    char* copy = static_cast<char*>(std::malloc(result.size() + 1));
    if (!copy) {
      write_error(err_buf, err_cap, "out of memory allocating decompiled Lua source");
      return -2;
    }
    if (!result.empty()) {
      std::memcpy(copy, result.data(), result.size());
    }
    copy[result.size()] = '\0';
    *out_buf = copy;
    *out_len = result.size();
    return 0;
  } catch (const std::exception& ex) {
    write_error(err_buf, err_cap, ex.what());
    return -3;
  } catch (...) {
    write_error(err_buf, err_cap, "internal error decompiling LuaJIT bytecode");
    return -4;
  }
}
