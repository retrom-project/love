#ifndef LOVE_RETROM_WASMFS_H
#define LOVE_RETROM_WASMFS_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifdef __EMSCRIPTEN__

void *retrom_content_init_shared(void);
void *retrom_content_data_ptr(void);
void retrom_content_add_file(const char *rel_path, uint32_t size_lo, uint32_t size_hi);
void retrom_save_seed_file(const char *rel_path, const uint8_t *data, uint32_t len);
void retrom_wasmfs_init(void);
void retrom_save_flush_all(void);
void retrom_content_abort(void);

#endif /* __EMSCRIPTEN__ */

#ifdef __cplusplus
}
#endif

#endif /* LOVE_RETROM_WASMFS_H */
