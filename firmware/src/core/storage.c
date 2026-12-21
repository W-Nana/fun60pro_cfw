#include "cfw/storage.h"

#include <string.h>

/* 編譯期硬體紅線斷言：持久化設定檔絕不可侵入 0x08032000 出廠磁軸校準保護區 */
_Static_assert(sizeof(cfw_config_blob_t) <=
                   (CFW_STORAGE_CAL_PROTECT_START - CFW_MEM_CONFIG_SECTOR_ADDR),
               "cfw_config_blob_t exceeds protected Flash budget before 0x08032000");

uint32_t cfw_crc32(const uint8_t *data, size_t len) {
    if (data == NULL) {
        return 0U;
    }
    uint32_t crc = 0xFFFFFFFFUL;
    for (size_t i = 0U; i < len; ++i) {
        crc ^= (uint32_t)data[i];
        for (uint32_t bit = 0U; bit < 8U; ++bit) {
            if ((crc & 1UL) != 0UL) {
                crc = (crc >> 1) ^ 0xEDB88320UL;
            } else {
                crc >>= 1;
            }
        }
    }
    return ~crc;
}

bool cfw_storage_range_is_safe(uint32_t addr, size_t len) {
    if (len == 0U) {
        return false;
    }
    uint64_t start = (uint64_t)addr;
    uint64_t end = start + (uint64_t)len;

    /* 嚴禁覆寫 Bootloader、Chip-ID 標頭或 App Slot 本身，僅允許位於 config 區之後 */
    if (start < (uint64_t)CFW_MEM_CONFIG_SECTOR_ADDR) {
        return false;
    }
    /* 不可超出 256 KB 內部 Flash 結尾 0x08040000 */
    if (end > 0x08040000ULL) {
        return false;
    }
    /* 嚴禁與出廠磁軸校準區 (0x08032000..0x080337FF) 有任何重疊 */
    if (start < (uint64_t)CFW_STORAGE_CAL_PROTECT_END &&
        end > (uint64_t)CFW_STORAGE_CAL_PROTECT_START) {
        return false;
    }
    return true;
}

void cfw_config_load_defaults(cfw_config_blob_t *cfg) {
    if (cfg == NULL) {
        return;
    }
    memset(cfg, 0, sizeof(*cfg));
    cfg->magic = CFW_STORAGE_MAGIC;
    cfg->schema_version = CFW_STORAGE_SCHEMA_VERSION;
    cfg->active_profile = 0U;
    cfg->usb_nkro_enable = 1U;
    cfg->polling_rate_hz = CFW_USB_POLLING_RATE_HZ;
    cfg->adc_filter_shift = 1U;
    cfg->gamepad_mode = 2U; /* 預設啟用 Classic HID Gamepad 模式（與 PID 0x1321 一致） */
    cfg->hs_mode = 1U;
    cfg->usb_force_fs = 0U;
    cfg->debounce_filter = 1U;
    cfg->rgb_dim_mins = 5U;
    cfg->rgb_off_mins = 10U;
    cfg->rgb_sleep_turn_off = 0U;
    cfg->switch_type = 0U;

    static const uint8_t k_default_gs[8] = {0x0AU, 0x04U, 0x08U, 0x05U, 0x10U, 0x0AU, 0x10U, 0x00U};
    memcpy(cfg->global_settings_pb, k_default_gs, sizeof(k_default_gs));
    cfg->global_settings_len = (uint8_t)sizeof(k_default_gs);

    static const uint8_t k_default_sc[6] = {0x12U, 0x02U, 0x08U, 0x00U, 0x18U, 0x01U};
    memcpy(cfg->sensor_cfg_pb, k_default_sc, sizeof(k_default_sc));
    cfg->sensor_cfg_len = (uint8_t)sizeof(k_default_sc);

    for (uint32_t p = 0U; p < CFW_MAX_PROFILES; ++p) {
        for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
            cfw_hall_config_default(&cfg->profiles[p].hall[k]);
        }
        cfw_hall_curves_load_defaults(cfg->profiles[p].curves);
        cfw_keymap_profile_load_default(&cfg->profiles[p].keymap);
        cfw_rgb_profile_default(&cfg->profiles[p].rgb);
        memset(&cfg->profiles[p].gamepad, 0, sizeof(cfg->profiles[p].gamepad));
        cfg->profiles[p].gamepad.main_curve = cfg->profiles[p].curves[CFW_CURVE_LINEAR];
        cfg->profiles[p].gamepad.override_keyboard = false;
        cfg->profiles[p].digital_enabled = true;
        cfg->profiles[p].tachyon_mode = 0U;
        cfg->profiles[p].dks_tick_rate = 2U; /* Wootility 預設 Tick30 (34 ms) */
        /* 預設 ProfileMetadata：field 1 = "Profile 1".."Profile 4" */
        uint8_t meta_def[11] = {
            0x0AU, 0x09U, 'P', 'r', 'o', 'f', 'i', 'l', 'e', ' ', (uint8_t)('1' + p),
        };
        memcpy(cfg->profiles[p].meta_pb, meta_def, sizeof(meta_def));
        cfg->profiles[p].meta_len = (uint8_t)sizeof(meta_def);
        /* Profile 2（index 1）預載經典類比手把映射（WASD=左搖桿、Space=Btn1、LShift=LT） */
        if (p == 1U) {
            cfg->profiles[p].gamepad.override_keyboard = true;
            cfg->profiles[p].gamepad.map[16] = 0x85U; /* W -> LS_Up / Y1 */
            cfg->profiles[p].gamepad.map[30] = 0x86U; /* S -> LS_Down / Y2 */
            cfg->profiles[p].gamepad.map[29] = 0x87U; /* A -> LS_Left / X1 */
            cfg->profiles[p].gamepad.map[31] = 0x88U; /* D -> LS_Right / X2 */
            cfg->profiles[p].gamepad.map[56] = 0x78U; /* Space -> Button1_0 / A */
            cfg->profiles[p].gamepad.map[41] = 0x8FU; /* LShift -> LeftTrigger / Throttle */
            cfg->profiles[p].gamepad.map[15] = 0x82U; /* Q -> LB / Button2_2 */
            cfg->profiles[p].gamepad.map[17] = 0x83U; /* E -> RB / Button2_3 */
        }
    }

    size_t body_len = offsetof(cfw_config_blob_t, crc32);
    cfg->crc32 = cfw_crc32((const uint8_t *)cfg, body_len);
}

cfw_storage_status_t cfw_storage_load(const cfw_flash_ops_t *ops, uint32_t base_addr,
                                      cfw_config_blob_t *out_cfg) {
    if (ops == NULL || ops->read == NULL || out_cfg == NULL) {
        return CFW_STORAGE_ERR_INVALID_ARG;
    }

    if (ops->read(base_addr, (uint8_t *)out_cfg, sizeof(*out_cfg), ops->user_ctx) != 0) {
        cfw_config_load_defaults(out_cfg);
        return CFW_STORAGE_ERR_IO;
    }

    size_t body_len = offsetof(cfw_config_blob_t, crc32);
    uint32_t expected_crc = cfw_crc32((const uint8_t *)out_cfg, body_len);

    if (out_cfg->magic != CFW_STORAGE_MAGIC ||
        out_cfg->schema_version != CFW_STORAGE_SCHEMA_VERSION ||
        out_cfg->active_profile >= CFW_MAX_PROFILES || out_cfg->crc32 != expected_crc) {
        cfw_config_load_defaults(out_cfg);
        return CFW_STORAGE_LOADED_DEFAULTS;
    }

    return CFW_STORAGE_OK;
}

cfw_storage_status_t cfw_storage_save(const cfw_flash_ops_t *ops, uint32_t base_addr,
                                      cfw_config_blob_t *cfg) {
    if (ops == NULL || ops->erase_sector == NULL || ops->write_words == NULL || cfg == NULL) {
        return CFW_STORAGE_ERR_INVALID_ARG;
    }

    size_t total_size = sizeof(*cfg);
    size_t padded_bytes = ((total_size + CFW_STORAGE_SECTOR_SIZE - 1U) / CFW_STORAGE_SECTOR_SIZE) *
                          CFW_STORAGE_SECTOR_SIZE;

    if ((base_addr % CFW_STORAGE_SECTOR_SIZE) != 0U ||
        !cfw_storage_range_is_safe(base_addr, padded_bytes)) {
        return CFW_STORAGE_ERR_PROTECTED_ADDR;
    }

    cfg->magic = CFW_STORAGE_MAGIC;
    cfg->schema_version = CFW_STORAGE_SCHEMA_VERSION;
    if (cfg->active_profile >= CFW_MAX_PROFILES) {
        cfg->active_profile = 0U;
    }
    size_t body_len = offsetof(cfw_config_blob_t, crc32);
    cfg->crc32 = cfw_crc32((const uint8_t *)cfg, body_len);

    size_t sector_count = padded_bytes / CFW_STORAGE_SECTOR_SIZE;
    for (size_t s = 0U; s < sector_count; ++s) {
        uint32_t sector_addr = base_addr + (uint32_t)(s * CFW_STORAGE_SECTOR_SIZE);
        if (ops->erase_sector(sector_addr, ops->user_ctx) != 0) {
            return CFW_STORAGE_ERR_IO;
        }
    }

    /* 以 32-bit word 為單位寫入 Flash */
    size_t word_count = (total_size + 3U) / 4U;
    if (ops->write_words(base_addr, (const uint32_t *)(const void *)cfg, word_count,
                         ops->user_ctx) != 0) {
        return CFW_STORAGE_ERR_IO;
    }

    return CFW_STORAGE_OK;
}
