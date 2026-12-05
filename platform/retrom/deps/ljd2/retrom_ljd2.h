/* Copyright (C) 2026 Retrom Project
 *
 * Pure in-memory C API wrapping marsinator358/luajit-decompiler-v2 (MIT)
 * to transparently decompile LuaJIT 2.0 (\x1bLJ\x01) and 2.1 (\x1bLJ\x02)
 * bytecode buffers into Lua 5.1-compatible UTF-8 source.
 */

#ifndef RETROM_LJD2_H
#define RETROM_LJD2_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Decompile a LuaJIT bytecode buffer (`data`, `size`) into a malloc-allocated
 * NUL-terminated UTF-8 Lua source buffer (`*out_buf`, `*out_len`).
 *
 * Returns 0 on success (caller must free(*out_buf)).
 * Returns non-zero on failure and writes a diagnostic into `err_buf` if provided.
 */
int retrom_decompile_luajit_bytecode(
    const uint8_t *data,
    size_t size,
    const char *chunkname,
    char **out_buf,
    size_t *out_len,
    char *err_buf,
    size_t err_cap);

#ifdef __cplusplus
}
#endif

#endif /* RETROM_LJD2_H */
