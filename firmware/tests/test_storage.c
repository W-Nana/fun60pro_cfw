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

static void test_storage_v8_linked_and_bounds(void) {
    mock_flash_t flash;
    memset(flash.mem, 0xFF, sizeof(flash.mem));
    flash.erase_count = 0U;

    const cfw_flash_ops_t ops = {
        .read = mock_read,
        .erase_sector = mock_erase,
        .write_words = mock_write_words,
        .user_ctx = &flash,
    };

    /* 驗證 v8 完整支援 260B 長路徑 LinkedApp、256B SensorConfig 與 Per-Profile save_tracker */
    cfw_config_blob_t cfg;
    cfw_config_load_defaults(&cfg);
    cfg.profiles[0].save_tracker = 42UL;
    cfg.linked_profile_count = 2U;
    cfg.linked_profiles[0].save_tracker = 9UL;
    cfg.linked_apps[0].count = 1U;
    cfg.linked_apps[0].lengths[0] = 260U;
    memset(cfg.linked_apps[0].entries[0], 0x5AU, 260U);
    cfg.sensor_cfg_len = 200U;
    memset(cfg.sensor_cfg_pb, 0x33U, 200U);

    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_save(&ops, MOCK_FLASH_BASE, &cfg));

    cfw_config_blob_t loaded;
    memset(&loaded, 0, sizeof(loaded));
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_load(&ops, MOCK_FLASH_BASE, &loaded));
    CFW_ASSERT_EQ_UINT(CFW_STORAGE_SCHEMA_VERSION, loaded.schema_version);
    CFW_ASSERT_EQ_UINT(42UL, loaded.profiles[0].save_tracker);
    CFW_ASSERT_EQ_UINT(9UL, loaded.linked_profiles[0].save_tracker);
    CFW_ASSERT_EQ_UINT(2U, loaded.linked_profile_count);
    CFW_ASSERT_EQ_UINT(260U, loaded.linked_apps[0].lengths[0]);
    CFW_ASSERT_EQ_UINT(0x5AU, loaded.linked_apps[0].entries[0][259]);
    CFW_ASSERT_EQ_UINT(200U, loaded.sensor_cfg_len);

    /* 越界 linked_profile_count 儲存前應被安全夾回上限，避免開機整片重設 */
    loaded.linked_profile_count = 99U;
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_save(&ops, MOCK_FLASH_BASE, &loaded));
    CFW_ASSERT_EQ_UINT(CFW_MAX_LINKED_PROFILES, loaded.linked_profile_count);
    CFW_ASSERT_EQ_INT(CFW_STORAGE_OK, cfw_storage_load(&ops, MOCK_FLASH_BASE, &cfg));
    CFW_ASSERT_EQ_UINT(CFW_MAX_LINKED_PROFILES, cfg.linked_profile_count);
}

int main(void) {
    printf("執行 Flash 持久化與 CRC32 單元測試...\n");
    CFW_RUN_TEST(test_storage_safety_boundaries);
    CFW_RUN_TEST(test_storage_save_load_and_corruption_fallback);
    CFW_RUN_TEST(test_storage_v8_linked_and_bounds);
    CFW_TEST_SUMMARY();
}
