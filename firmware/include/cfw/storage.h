#ifndef CFW_STORAGE_H
#define CFW_STORAGE_H

#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Flash 持久化抽象介面（依賴注入設計）
 *
 * 實機環境由 AT32F405 EFC 驅動實作；主機單元測試則可注入記憶體陣列模擬器。
 */
typedef struct {
    int (*read)(uint32_t addr, uint8_t *buf, size_t len, void *user_ctx);
    int (*erase_sector)(uint32_t addr, void *user_ctx);
    int (*write_words)(uint32_t addr, const uint32_t *words, size_t word_count, void *user_ctx);
    void *user_ctx;
} cfw_flash_ops_t;

#ifdef __cplusplus
}
#endif

#endif /* CFW_STORAGE_H */
