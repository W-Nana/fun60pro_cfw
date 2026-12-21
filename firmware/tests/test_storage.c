#include "cfw/storage.h"
#include "test_harness.h"

#include <string.h>

#define MOCK_FLASH_BASE 0x08028000UL
#define MOCK_FLASH_SIZE (40U * 1024U) /* 0x08028000 .. 0x08031FFF，止於出廠校準區之前 */

typedef struct {
    uint8_t mem[MOCK_FLASH_SIZE];
    uint32_t erase_count;
} mock_flash_t;

static int mock_read(uint32_t addr, uint8_t *buf, size_t len, void *ctx) {
    mock_flash_t *f = (mock_flash_t *)ctx;
    if (addr < MOCK_FLASH_BASE || (addr - MOCK_FLASH_BASE) + len > MOCK_FLASH_SIZE) {
        return -1;
    }
    memcpy(buf, &f->mem[addr - MOCK_FLASH_BASE], len);
    return 0;
}

static int mock_erase(uint32_t addr, void *ctx) {
    mock_flash_t *f = (mock_flash_t *)ctx;
    if (addr < MOCK_FLASH_BASE ||
        (addr - MOCK_FLASH_BASE) + CFW_STORAGE_SECTOR_SIZE > MOCK_FLASH_SIZE) {
        return -1;
    }
    memset(&f->mem[addr - MOCK_FLASH_BASE], 0xFF, CFW_STORAGE_SECTOR_SIZE);
    f->erase_count++;
    return 0;
}

static int mock_write_words(uint32_t addr, const uint32_t *words, size_t count, void *ctx) {
    mock_flash_t *f = (mock_flash_t *)ctx;
    size_t len = count * 4U;
    if (addr < MOCK_FLASH_BASE || (addr - MOCK_FLASH_BASE) + len > MOCK_FLASH_SIZE) {
        return -1;
    }
    memcpy(&f->mem[addr - MOCK_FLASH_BASE], words, len);
    return 0;
}

static void test_storage_safety_boundaries(void) {
    /* 確認設定結構總容量不超過 40 KB，絕不會觸及 0x08032000 出廠校準區 */
    CFW_ASSERT_TRUE(sizeof(cfw_config_blob_t) <= MOCK_FLASH_SIZE);
    CFW_ASSERT_TRUE(cfw_storage_range_is_safe(0x08028000UL, sizeof(cfw_config_blob_t)));

    /* Bootloader、App Slot 與出廠校準區皆必須被拒絕 */
    CFW_ASSERT_TRUE(!cfw_storage_range_is_safe(0x08000000UL, 2048U));
    CFW_ASSERT_TRUE(!cfw_storage_range_is_safe(0x08005200UL, 2048U));
    CFW_ASSERT_TRUE(!cfw_storage_range_is_safe(0x08032000UL, 2048U));
    CFW_ASSERT_TRUE(!cfw_storage_range_is_safe(0x08031800UL, 4096U));
}

static void test_storage_save_load_and_corruption_fallback(void) {
    mock_flash_t flash;
    memset(flash.mem, 0xFF, sizeof(flash.mem));
    flash.erase_count = 0U;

    const cfw_flash_ops_t ops = {
        .read = mock_read,
        .erase_sector = mock_erase,
        .write_words = mock_write_words,
        .user_ctx = &flash,
    };

    cfw_config_blob_t cfg;
    /* 空白 Flash 應自動回傳預設值 */
    CFW_ASSERT_EQ_INT(CFW_STORAGE_LOADED_DEFAULTS, cfw_storage_load(&ops, MOCK_FLASH_BASE, &cfg));
    CFW_ASSERT_EQ_UINT(0U, cfg.active_profile);

    /* 修改部分設定並儲存 */
    cfg.active_profile = 2U;
    cfg.profiles[2].hall[9].actuation_cmm = 30U;
    cfg.profiles[2].hall[9].rapid_trigger_enable = true;
    cfg.profiles[2].rgb.brightness = 123U;
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_save(&ops, MOCK_FLASH_BASE, &cfg));
    uint32_t first_erases = flash.erase_count;
    CFW_ASSERT_TRUE(first_erases > 0U);

    /* 智慧差分檢查：完全相同內容再次存檔應為 0 次擦除；僅改動單一欄位只擦極少 Sector */
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_save(&ops, MOCK_FLASH_BASE, &cfg));
    CFW_ASSERT_EQ_UINT(first_erases, flash.erase_count);
    cfg.profiles[2].rgb.brightness = 124U;
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_save(&ops, MOCK_FLASH_BASE, &cfg));
    uint32_t delta_erases = flash.erase_count - first_erases;
    CFW_ASSERT_TRUE(delta_erases >= 1U && delta_erases <= 3U);
    cfg.profiles[2].rgb.brightness = 123U;
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_save(&ops, MOCK_FLASH_BASE, &cfg));

    /* 寫入受保護區域應被拒絕 */
    CFW_ASSERT_EQ_INT(CFW_STORAGE_ERR_PROTECTED_ADDR,
                      cfw_storage_save(&ops, CFW_STORAGE_CAL_PROTECT_START, &cfg));

    /* 重新載入應完整還原 */
    cfw_config_blob_t loaded;
    memset(&loaded, 0, sizeof(loaded));
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_load(&ops, MOCK_FLASH_BASE, &loaded));
    CFW_ASSERT_EQ_UINT(2U, loaded.active_profile);
    CFW_ASSERT_EQ_UINT(30U, loaded.profiles[2].hall[9].actuation_cmm);
    CFW_ASSERT_TRUE(loaded.profiles[2].hall[9].rapid_trigger_enable);
    CFW_ASSERT_EQ_UINT(123U, loaded.profiles[2].rgb.brightness);

    /* 模擬位元翻轉損毀：應偵測 CRC 失敗並安全回退預設值 */
    flash.mem[32] ^= 0xFFU;
    CFW_ASSERT_EQ_INT(CFW_STORAGE_LOADED_DEFAULTS,
                      cfw_storage_load(&ops, MOCK_FLASH_BASE, &loaded));
    CFW_ASSERT_EQ_UINT(0U, loaded.active_profile);
}

static void test_storage_v6_to_v7_migration(void) {
    mock_flash_t flash;
    memset(flash.mem, 0xFF, sizeof(flash.mem));
    flash.erase_count = 0U;

    const cfw_flash_ops_t ops = {
        .read = mock_read,
        .erase_sector = mock_erase,
        .write_words = mock_write_words,
        .user_ctx = &flash,
    };

    /* 建構一份合法的 v6 設定檔映像（CRC32 緊接於 profiles[CFW_MAX_PROFILES] 之後） */
    cfw_config_blob_t legacy;
    cfw_config_load_defaults(&legacy);
    legacy.schema_version = CFW_STORAGE_SCHEMA_VERSION_V6;
    legacy.active_profile = 1U;
    legacy.profiles[0].hall[16].actuation_cmm = 20U;
    legacy.profiles[0].hall[16].rapid_trigger_enable = true;
    legacy.profiles[1].rgb.brightness = 77U;
    legacy.rgb_off_mins = 1U;

    size_t v6_body_len = offsetof(cfw_config_blob_t, linked_profile_count);
    uint32_t v6_crc = cfw_crc32((const uint8_t *)&legacy, v6_body_len);
    memcpy(flash.mem, &legacy, v6_body_len);
    memcpy(&flash.mem[v6_body_len], &v6_crc, sizeof(v6_crc));

    cfw_config_blob_t migrated;
    memset(&migrated, 0, sizeof(migrated));
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_load(&ops, MOCK_FLASH_BASE, &migrated));
    CFW_ASSERT_EQ_UINT(CFW_STORAGE_SCHEMA_VERSION, migrated.schema_version);
    CFW_ASSERT_EQ_UINT(1U, migrated.active_profile);
    CFW_ASSERT_EQ_UINT(20U, migrated.profiles[0].hall[16].actuation_cmm);
    CFW_ASSERT_TRUE(migrated.profiles[0].hall[16].rapid_trigger_enable);
    CFW_ASSERT_EQ_UINT(77U, migrated.profiles[1].rgb.brightness);
    CFW_ASSERT_EQ_UINT(1U, migrated.rgb_off_mins);
    CFW_ASSERT_EQ_UINT(0U, migrated.linked_profile_count);
}

int main(void) {
    printf("執行 Flash 持久化與 CRC32 單元測試...\n");
    CFW_RUN_TEST(test_storage_safety_boundaries);
    CFW_RUN_TEST(test_storage_save_load_and_corruption_fallback);
    CFW_RUN_TEST(test_storage_v6_to_v7_migration);
    CFW_TEST_SUMMARY();
}
