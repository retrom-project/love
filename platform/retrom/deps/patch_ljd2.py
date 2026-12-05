#!/usr/bin/env python3
"""Patch marsinator358/luajit-decompiler-v2 (MIT, commit 6a8a0cec) for portable
C++20 / Emscripten static in-memory library compilation targeting PUC Lua 5.1:
1. Replace Win32 headers/file I/O with pure in-memory buffer input and string output.
2. Fix MSVC-only constructs (backslash #includes, extra qualification, struct access).
3. Target Lua 5.1 output:
   - Never emit UTF-8 BOM.
   - Emit \\DDD decimal string escapes (avoiding PUC Lua 5.1 \\xHH corruption).
   - Restrict Ast::check_valid_name to ASCII (< 0x7F) and treat 'goto' as reserved.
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
        print("usage: patch_ljd2.py <ljd2-source-dir>", file=sys.stderr)
        return 2
    root = pathlib.Path(sys.argv[1])

    # 1. main.h: portable C++20 headers, unsigned-char check for GCC/Clang, no Win32
    main_h = root / "main.h"
    main_h.write_text(
        """#pragma once

#if !defined(_CHAR_UNSIGNED) && !defined(__CHAR_UNSIGNED__)
#error Default char is not unsigned! Pass -funsigned-char.
#endif

#include <bit>
#include <cmath>
#include <cstdint>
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

    # 2. Fix backslash includes in .cpp files
    for rel in ("ast/ast.cpp", "bytecode/bytecode.cpp", "bytecode/prototype.cpp", "lua/lua.cpp"):
        p = root / rel
        txt = p.read_text(encoding="utf-8")
        if '#include "..\\main.h"' in txt:
            p.write_text(txt.replace('#include "..\\main.h"', '#include "../main.h"', 1), encoding="utf-8")

    # 3. Remove MSVC extra qualification on nested class/struct definitions inside headers
    for rel, prefix in (
        ("bytecode/prototype.h", "Bytecode::"),
        ("bytecode/constants.h", "Bytecode::"),
        ("bytecode/instructions.h", "Bytecode::"),
        ("ast/building_blocks.h", "Ast::"),
        ("ast/conditionBuilder.h", "Ast::"),
        ("ast/function.h", "Ast::"),
    ):
        p = root / rel
        txt = p.read_text(encoding="utf-8")
        txt = txt.replace(f"class {prefix}", "class ").replace(f"struct {prefix}", "struct ")
        p.write_text(txt, encoding="utf-8")

    # 4. bytecode/bytecode.h + bytecode.cpp: in-memory buffer reader (zero Win32/FS)
    patch_once(
        root / "bytecode/bytecode.h",
        "\tBytecode(const std::string& filePath);",
        "\tBytecode(const uint8_t* inputData, size_t inputSize, const std::string& filePath);",
        "Bytecode ctor decl",
    )
    patch_once(
        root / "bytecode/bytecode.h",
        "\tHANDLE file = INVALID_HANDLE_VALUE;\n\tuint64_t fileSize = 0;\n\tuint64_t bytesUnread = 0;",
        "\tconst uint8_t* inputData = nullptr;\n\tsize_t inputOffset = 0;\n\tuint64_t fileSize = 0;\n\tuint64_t bytesUnread = 0;",
        "Bytecode buffer members",
    )
    patch_once(
        root / "bytecode/bytecode.cpp",
        "Bytecode::Bytecode(const std::string& filePath) : filePath(filePath) {}",
        "Bytecode::Bytecode(const uint8_t* inputData, size_t inputSize, const std::string& filePath) : filePath(filePath), inputData(inputData), fileSize(inputSize) {}",
        "Bytecode ctor def",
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
\tassert(inputData != nullptr && fileSize >= MIN_FILE_SIZE, "File is too small or empty", filePath, DEBUG_INFO);
\tinputOffset = 0;
\tbytesUnread = fileSize;
}

void Bytecode::close_file() {
}

void Bytecode::read_file(const uint32_t& byteCount) {
\tassert(bytesUnread >= byteCount, "Read would exceed end of file", filePath, DEBUG_INFO);
\tfileBuffer.resize(byteCount);
\tif (byteCount > 0) {
\t\tstd::memcpy(fileBuffer.data(), inputData + inputOffset, byteCount);
\t\tinputOffset += byteCount;
\t}
\tbytesUnread -= byteCount;
}""",
        "Bytecode Win32 I/O replacement",
    )

    # 5. ast/ast.h: fix private/public struct Local/SlotScope and stray semicolon
    patch_once(
        root / "ast/ast.h",
        """\tstruct Local;
\tstruct SlotScope;
\tstruct ConditionBuilder;

public:""",
        """\tstruct ConditionBuilder;

public:
\tstruct Local;
\tstruct SlotScope;""",
        "ast.h Local/SlotScope visibility",
    )
    patch_once(
        root / "ast/ast.h",
        '#include "conditionBuilder.h";',
        '#include "conditionBuilder.h"',
        "ast.h stray semicolon",
    )

    # 6. ast/ast.cpp: Lua 5.1 target — reject >= 0x7F (non-ASCII bare keys) and 'goto' keyword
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

\tif (!constant->string.size() || (uint8_t)constant->string.front() < 'A' || (uint8_t)constant->string.front() >= 0x7F) return;

\tfor (uint32_t i = constant->string.size(); i--;) {
\t\tif ((uint8_t)constant->string[i] < '0' || (uint8_t)constant->string[i] >= 0x7F) return;""",
        "ast.cpp check_valid_name ASCII + goto",
    )

    # 7. lua/lua.h + lua.cpp: in-memory output, omit UTF-8 BOM, emit \DDD decimal escapes
    patch_once(
        root / "lua/lua.h",
        "\tconst std::string filePath;",
        "\tconst std::string filePath;\n\tconst std::string& output() const { return writeBuffer; }",
        "Lua output getter",
    )
    patch_once(
        root / "lua/lua.h",
        "\tHANDLE file = INVALID_HANDLE_VALUE;",
        "\t/* in-memory output buffer only */",
        "Lua remove Win32 HANDLE",
    )
    patch_once(
        root / "lua/lua.cpp",
        "\tif (!unrestrictedAscii) write(UTF8_BOM);",
        "\t/* Omit UTF-8 BOM for PUC Lua 5.1 compatibility. */",
        "Lua omit UTF-8 BOM",
    )
    patch_once(
        root / "lua/lua.cpp",
        """void Lua::write_string(const std::string& string) {
\tchar escapeSequence[] = "\\\\x00";
\tuint32_t value;
\tuint8_t digit;""",
        """void Lua::write_string(const std::string& string) {
\tchar escapeSequence[] = "\\\\000";
\tuint32_t value;""",
        "Lua write_string header",
    )
    patch_once(
        root / "lua/lua.cpp",
        """\t\tfor (uint8_t j = 2; j--;) {
\t\t\tdigit = (string[i] >> j * 4) & 0xF;
\t\t\tescapeSequence[3 - j] = digit >= 0xA ? 'A' + digit - 0xA : '0' + digit;
\t\t}

\t\twriteBuffer += escapeSequence;""",
        """\t\tuint8_t b = static_cast<uint8_t>(string[i]);
\t\tescapeSequence[1] = static_cast<char>('0' + (b / 100));
\t\tescapeSequence[2] = static_cast<char>('0' + ((b / 10) % 10));
\t\tescapeSequence[3] = static_cast<char>('0' + (b % 10));

\t\twriteBuffer += escapeSequence;""",
        "Lua write_string decimal escape",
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
        """void Lua::create_file() {
}

void Lua::close_file() {
}

void Lua::write_file() {
}""",
        "Lua in-memory file stubs",
    )

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
