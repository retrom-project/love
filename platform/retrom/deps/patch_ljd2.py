#!/usr/bin/env python3
"""Patch marsinator358/luajit-decompiler-v2 (6a8a0cec) for portable C++20 / Emscripten
in-memory Lua 5.1 target decompilation:
1. Replace Win32 API headers/pragma/file I/O with pure in-memory buffer -> std::string API.
2. Fix GCC/Clang C++20 portability (forward-slash #include paths, remove extra class
   qualification on nested definitions, fix Local/SlotScope access specifiers, __CHAR_UNSIGNED__).
3. Apply Lua 5.1 target fixes:
   - Never emit UTF-8 BOM.
   - Emit 3-digit decimal escapes (\\DDD) instead of \\xHH (PUC Lua 5.1 does not support \\xHH).
   - Restrict Ast::check_valid_name to ASCII (< 0x80) and treat `goto` as a keyword.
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


def replace_all(path: pathlib.Path, old: str, new: str) -> None:
    text = path.read_text(encoding="utf-8")
    if old in text:
        path.write_text(text.replace(old, new), encoding="utf-8")


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: patch_ljd2.py <ljd2-source-dir>", file=sys.stderr)
        return 2
    root = pathlib.Path(sys.argv[1])

    # 1. Portable main.h (no Win32 headers, standard C++20, __CHAR_UNSIGNED__ check)
    (root / "main.h").write_text(
        """#if !defined(_CHAR_UNSIGNED) && !defined(__CHAR_UNSIGNED__)
#error Default char is not unsigned! Build with -funsigned-char.
#endif

#include <bit>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <vector>

#define DEBUG_INFO __FUNCTION__, __FILE__, __LINE__

constexpr char PROGRAM_NAME[] = "LuaJIT Decompiler v2";
constexpr uint64_t DOUBLE_SIGN = 0x8000000000000000ULL;
constexpr uint64_t DOUBLE_EXPONENT = 0x7FF0000000000000ULL;
constexpr uint64_t DOUBLE_FRACTION = 0x000FFFFFFFFFFFFFULL;
constexpr uint64_t DOUBLE_SPECIAL = DOUBLE_EXPONENT;
constexpr uint64_t DOUBLE_NEGATIVE_ZERO = DOUBLE_SIGN;

void print(const std::string& message);
void print_progress_bar(const double& progress = 0, const double& total = 100);
void erase_progress_bar();
void assert(const bool& assertion, const std::string& message, const std::string& filePath, const std::string& function, const std::string& source, const uint32_t& line);
std::string byte_to_string(const uint8_t& byte);

class Bytecode;
class Ast;
class Lua;

#include "bytecode/bytecode.h"
#include "ast/ast.h"
#include "lua/lua.h"
""",
        encoding="utf-8",
    )

    # 2. Forward-slash include in .cpp files
    for rel in (
        "ast/ast.cpp",
        "bytecode/bytecode.cpp",
        "bytecode/prototype.cpp",
        "lua/lua.cpp",
    ):
        replace_all(root / rel, '#include "..\\main.h"', '#include "../main.h"')

    # 3. Remove MSVC extra-qualification on nested struct/class definitions
    for rel in ("ast/building_blocks.h", "ast/conditionBuilder.h", "ast/function.h"):
        replace_all(root / rel, "struct Ast::", "struct ")
    for rel in ("bytecode/constants.h", "bytecode/instructions.h"):
        replace_all(root / rel, "struct Bytecode::", "struct ")
    replace_all(root / "bytecode/prototype.h", "class Bytecode::Prototype", "class Prototype")

    # 4. Fix Local / SlotScope access mismatch and stray semicolon in ast/ast.h
    patch_once(
        root / "ast/ast.h",
        """\tstruct Local;
\tstruct SlotScope;
\tstruct ConditionBuilder;

public:
\tstruct Expression;""",
        """\tstruct ConditionBuilder;

public:
\tstruct Local;
\tstruct SlotScope;
\tstruct Expression;""",
        "ast.h Local/SlotScope visibility",
    )
    replace_all(root / "ast/ast.h", '#include "conditionBuilder.h";', '#include "conditionBuilder.h"')

    # 5. Pure in-memory Bytecode reader (no Win32 CreateFileA/ReadFile/HANDLE)
    patch_once(
        root / "bytecode/bytecode.h",
        """\tBytecode(const std::string& filePath);
\t~Bytecode();""",
        """\tBytecode(const uint8_t* data, size_t size, const std::string& filePath);
\t~Bytecode();""",
        "bytecode.h constructor",
    )
    patch_once(
        root / "bytecode/bytecode.h",
        """\tHANDLE file = INVALID_HANDLE_VALUE;
\tuint64_t fileSize = 0;""",
        """\tconst uint8_t* inputData = nullptr;
\tsize_t inputSize = 0;
\tsize_t readPos = 0;
\tuint64_t fileSize = 0;""",
        "bytecode.h fields",
    )
    patch_once(
        root / "bytecode/bytecode.cpp",
        "Bytecode::Bytecode(const std::string& filePath) : filePath(filePath) {}",
        "Bytecode::Bytecode(const uint8_t* data, size_t size, const std::string& filePath)\n\t: filePath(filePath), inputData(data), inputSize(size) {}",
        "bytecode.cpp constructor",
    )
    patch_once(
        root / "bytecode/bytecode.cpp",
        """void Bytecode::open_file() {
\tfile = CreateFileA(filePath.c_str(), GENERIC_READ, NULL, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
\tassert(file != INVALID_HANDLE_VALUE, "Unable to open file", filePath, DEBUG_INFO);
\tfileSize |= (uint64_t)GetFileSize(file, (DWORD*)&fileSize) << 32;
\tfileSize = (fileSize >> 32) | (fileSize << 32);
\tassert(fileSize >= MIN_FILE_SIZE, "File is too small or empty", filePath, DEBUG_INFO);
\tbytesUnread = fileSize;
}

void Bytecode::close_file() {
\tif (file == INVALID_HANDLE_VALUE) return;
\tCloseHandle(file);
\tfile = INVALID_HANDLE_VALUE;
}

void Bytecode::read_file(const uint32_t& byteCount) {
\tassert(bytesUnread >= byteCount, "Read would exceed end of file", filePath, DEBUG_INFO);
\tfileBuffer.resize(byteCount);
\tDWORD bytesRead = 0;
\tassert(ReadFile(file, fileBuffer.data(), byteCount, &bytesRead, NULL) && !(byteCount - bytesRead), "Failed to read file", filePath, DEBUG_INFO);
\tbytesUnread -= byteCount;
}""",
        """void Bytecode::open_file() {
\tassert(inputData != nullptr && inputSize >= MIN_FILE_SIZE, "Bytecode buffer is too small or empty", filePath, DEBUG_INFO);
\tfileSize = static_cast<uint64_t>(inputSize);
\tbytesUnread = fileSize;
\treadPos = 0;
}

void Bytecode::close_file() {
}

void Bytecode::read_file(const uint32_t& byteCount) {
\tassert(bytesUnread >= byteCount, "Read would exceed end of buffer", filePath, DEBUG_INFO);
\tfileBuffer.resize(byteCount);
\tif (byteCount > 0) {
\t\tstd::memcpy(fileBuffer.data(), inputData + readPos, byteCount);
\t\treadPos += byteCount;
\t\tbytesUnread -= byteCount;
\t}
}""",
        "bytecode.cpp memory reader",
    )

    # 6. Pure in-memory Lua writer + Lua 5.1 target fixes (no BOM, \DDD decimal escapes)
    patch_once(
        root / "lua/lua.h",
        """\tconst std::string filePath;

private:""",
        """\tconst std::string filePath;
\tconst std::string& output() const { return writeBuffer; }
\tstd::string take_output() { return std::move(writeBuffer); }

private:""",
        "lua.h output accessor",
    )
    patch_once(
        root / "lua/lua.h",
        "\tstatic constexpr char NEW_LINE[] = \"\\r\\n\";",
        "\tstatic constexpr char NEW_LINE[] = \"\\n\";",
        "lua.h newline",
    )
    patch_once(
        root / "lua/lua.h",
        "\tHANDLE file = INVALID_HANDLE_VALUE;\n",
        "\t/* in-memory output only */\n",
        "lua.h HANDLE field",
    )
    patch_once(
        root / "lua/lua.cpp",
        """\tcreate_file();
\twrite_file();
\tclose_file();
\terase_progress_bar();""",
        """\t/* in-memory output only */
\terase_progress_bar();""",
        "lua.cpp skip disk write",
    )
    patch_once(
        root / "lua/lua.cpp",
        """void Lua::write_header() {
\tif (!unrestrictedAscii) write(UTF8_BOM);""",
        """void Lua::write_header() {
\t/* Omit UTF-8 BOM for PUC Lua 5.1 parser compatibility. */""",
        "lua.cpp omit BOM",
    )
    patch_once(
        root / "lua/lua.cpp",
        """\t\tfor (uint8_t j = 2; j--;) {
\t\t\tdigit = (string[i] >> j * 4) & 0xF;
\t\t\tescapeSequence[3 - j] = digit >= 0xA ? 'A' + digit - 0xA : '0' + digit;
\t\t}

\t\twriteBuffer += escapeSequence;""",
        """\t\t{
\t\t\tchar decEscape[5];
\t\t\tstd::snprintf(decEscape, sizeof(decEscape), "\\\\%03u", static_cast<unsigned>(static_cast<uint8_t>(string[i])));
\t\t\twriteBuffer += decEscape;
\t\t}""",
        "lua.cpp decimal string escapes",
    )
    patch_once(
        root / "lua/lua.cpp",
        """void Lua::create_file() {
#ifndef _DEBUG
\tif (!forceOverwrite) {
\t\tfile = CreateFileA(filePath.c_str(), GENERIC_READ, NULL, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);

\t\tif (file != INVALID_HANDLE_VALUE) {
\t\t\tclose_file();
\t\t\tassert(MessageBoxA(NULL, ("The file " + filePath + " already exists.\\n\\nDo you want to overwrite it?").c_str(), PROGRAM_NAME, MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) == IDYES,
\t\t\t\t"File already exists", filePath, DEBUG_INFO);
\t\t}
\t}
#endif
\tfile = CreateFileA(filePath.c_str(), GENERIC_WRITE, NULL, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, NULL);
\tassert(file != INVALID_HANDLE_VALUE, "Unable to create file", filePath, DEBUG_INFO);
}

void Lua::close_file() {
\tif (file == INVALID_HANDLE_VALUE) return;
\tCloseHandle(file);
\tfile = INVALID_HANDLE_VALUE;
}

void Lua::write_file() {
\tDWORD charsWritten = 0;
\tassert(WriteFile(file, writeBuffer.data(), writeBuffer.size(), &charsWritten, NULL) && !(writeBuffer.size() - charsWritten), "Failed writing to file", filePath, DEBUG_INFO);
\twriteBuffer.clear();
\twriteBuffer.shrink_to_fit();
}""",
        """void Lua::create_file() {}
void Lua::close_file() {}
void Lua::write_file() {}""",
        "lua.cpp stub disk methods",
    )

    # 7. Restrict Ast::check_valid_name to ASCII (< 0x80) and add `goto` keyword
    patch_once(
        root / "ast/ast.cpp",
        """\tstatic const std::string KEYWORDS[] = {
\t\t"and", "break", "do", "else", "elseif", "end", "false",
\t\t"for", "function", "if", "in", "local", "nil", "not",
\t\t"or", "repeat", "return", "then", "true", "until", "while"
\t};

\tif (!constant->string.size() || constant->string.front() < 'A') return;

\tfor (uint32_t i = constant->string.size(); i--;) {
\t\tif (constant->string[i] < '0') return;""",
        """\tstatic const std::string KEYWORDS[] = {
\t\t"and", "break", "do", "else", "elseif", "end", "false",
\t\t"for", "function", "goto", "if", "in", "local", "nil", "not",
\t\t"or", "repeat", "return", "then", "true", "until", "while"
\t};

\tif (!constant->string.size() || constant->string.front() < 'A' || constant->string.front() >= 0x80) return;

\tfor (uint32_t i = constant->string.size(); i--;) {
\t\tif (constant->string[i] < '0' || constant->string[i] >= 0x80) return;""",
        "ast.cpp check_valid_name ASCII & goto",
    )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
