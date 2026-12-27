#include "cfw/storage.h"

#include "cfw/board_tables.h"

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

void cfw_user_profile_load_defaults(cfw_user_profile_t *prof, uint32_t profile_index,
                                    bool is_linked) {
    if (prof == NULL) {
        return;
    }
    memset(prof, 0, sizeof(*prof));
    for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
        cfw_hall_config_default(&prof->hall[k]);
    }
    cfw_hall_curves_load_defaults(prof->curves);
    cfw_keymap_profile_load_default(&prof->keymap);
    cfw_rgb_profile_default(&prof->rgb);
    prof->gamepad.main_curve = prof->curves[CFW_CURVE_LINEAR];
    prof->gamepad.override_keyboard = false;
    prof->digital_enabled = true;
    prof->tachyon_mode = 0U;
    prof->dks_tick_rate = 2U; /* Wootility 預設 Tick30 (34 ms) */
    prof->save_tracker = 1UL; /* 非 0 初始值，避免觸發 Wootility 首次開箱導覽 */

    if (is_linked) {
        uint8_t meta_def[10] = {
            0x0AU, 0x08U, 'L', 'i', 'n', 'k', 'e', 'd', ' ', (uint8_t)('1' + (profile_index % 9U)),
        };
        memcpy(prof->meta_pb, meta_def, sizeof(meta_def));
        prof->meta_len = (uint8_t)sizeof(meta_def);
        return;
    }

    /* 預設 ProfileMetadata：field 1 = "Profile 1".."Profile 4" */
    uint8_t meta_def[11] = {
        0x0AU, 0x09U, 'P', 'r', 'o', 'f', 'i', 'l', 'e', ' ', (uint8_t)('1' + (profile_index % 9U)),
    };
    memcpy(prof->meta_pb, meta_def, sizeof(meta_def));
    prof->meta_len = (uint8_t)sizeof(meta_def);
    /* Profile 2（index 1）預載經典類比手把映射（依實體 HID 鍵碼自動定位，相容 60%/75% 佈局） */
    if (profile_index == 1U) {
        static const struct {
            uint8_t hid;
            uint8_t gp_code;
        } k_def_gp[8] = {
            {0x1AU, 0x85U}, /* W -> LS_Up / Y1 */
            {0x16U, 0x86U}, /* S -> LS_Down / Y2 */
            {0x04U, 0x87U}, /* A -> LS_Left / X1 */
            {0x07U, 0x88U}, /* D -> LS_Right / X2 */
            {0x2CU, 0x78U}, /* Space -> Button1_0 / A */
            {0xE1U, 0x8FU}, /* LShift -> LeftTrigger / Throttle */
            {0x14U, 0x82U}, /* Q -> LB / Button2_2 */
            {0x08U, 0x83U}, /* E -> RB / Button2_3 */
        };
        prof->gamepad.override_keyboard = true;
        for (uint32_t m = 0U; m < 8U; ++m) {
            for (uint32_t k = 0U; k < CFW_MATRIX_KEY_COUNT; ++k) {
                if (CFW_BOARD_DEFAULT_KEYCODES[k] == k_def_gp[m].hid) {
                    prof->gamepad.map[k] = k_def_gp[m].gp_code;
                    break;
                }
            }
        }
    }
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
#ifdef CFW_HALL_DEFAULT_SWITCH_TYPE
    cfg->switch_type = (uint8_t)CFW_HALL_DEFAULT_SWITCH_TYPE;
#else
    cfg->switch_type = 0U;
#endif

    static const uint8_t k_default_gs[8] = {0x0AU, 0x04U, 0x08U, 0x05U, 0x10U, 0x0AU, 0x10U, 0x00U};
    memcpy(cfg->global_settings_pb, k_default_gs, sizeof(k_default_gs));
    cfg->global_settings_len = (uint8_t)sizeof(k_default_gs);

    const uint8_t default_sc[6] = {0x12U, 0x02U, 0x08U, cfg->switch_type, 0x18U, 0x01U};
    memcpy(cfg->sensor_cfg_pb, default_sc, sizeof(default_sc));
    cfg->sensor_cfg_len = (uint16_t)sizeof(default_sc);

    for (uint32_t p = 0U; p < CFW_MAX_PROFILES; ++p) {
        cfw_user_profile_load_defaults(&cfg->profiles[p], p, false);
    }
    cfg->linked_profile_count = 0U;
    for (uint32_t p = 0U; p < CFW_MAX_LINKED_PROFILES; ++p) {
        cfw_user_profile_load_defaults(&cfg->linked_profiles[p], p, true);
    }

    size_t body_len = offsetof(cfw_config_blob_t, crc32);
    cfg->crc32 = cfw_crc32((const uint8_t *)cfg, body_len);
}

static void migrate_legacy_frow_fn_profiles(cfw_user_profile_t *prof) {
    /* 具備實體 F 列（0x3A=F1）之 75%/TKL 板載舊版 Flash 升級：
     * 若 Fn+1..4 仍保留 60% 預設 F1..F4 (0x3A..0x3D)，自動升級為直切 Profile 1..4 */
    bool has_physical_f1 = false;
    int num_idx[4] = {-1, -1, -1, -1};
    for (uint32_t i = 0U; i < CFW_MATRIX_KEY_COUNT; ++i) {
        uint8_t kc = CFW_BOARD_DEFAULT_KEYCODES[i];
        if (kc == 0x3AU) {
            has_physical_f1 = true;
        } else if (kc >= 0x1EU && kc <= 0x21U) {
            num_idx[kc - 0x1EU] = (int)i;
        }
    }
    if (!has_physical_f1) {
        return;
    }
    for (uint32_t n = 0U; n < 4U; ++n) {
        if (num_idx[n] < 0) {
            return;
        }
        uint8_t fn_kc = prof->keymap.keys[num_idx[n]].fn_keycode;
        if (fn_kc != CFW_KEYCODE_TRANSPARENT && fn_kc != (uint8_t)(0x3AU + n)) {
            return;
        }
    }
    prof->keymap.keys[num_idx[0]].fn_keycode = CFW_KEYCODE_PROFILE_0;
    prof->keymap.keys[num_idx[1]].fn_keycode = CFW_KEYCODE_PROFILE_1;
    prof->keymap.keys[num_idx[2]].fn_keycode = CFW_KEYCODE_PROFILE_2;
    prof->keymap.keys[num_idx[3]].fn_keycode = CFW_KEYCODE_PROFILE_3;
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
        out_cfg->active_profile >= CFW_MAX_PROFILES ||
        out_cfg->linked_profile_count > CFW_MAX_LINKED_PROFILES ||
        out_cfg->sensor_cfg_len > CFW_SENSOR_CFG_MAX ||
        out_cfg->global_settings_len > CFW_GLOBAL_SETTINGS_MAX || out_cfg->crc32 != expected_crc) {
        cfw_config_load_defaults(out_cfg);
        return CFW_STORAGE_LOADED_DEFAULTS;
    }

    for (uint32_t p = 0U; p < CFW_MAX_PROFILES; ++p) {
        migrate_legacy_frow_fn_profiles(&out_cfg->profiles[p]);
    }
    for (uint32_t p = 0U; p < CFW_MAX_LINKED_PROFILES; ++p) {
        migrate_legacy_frow_fn_profiles(&out_cfg->linked_profiles[p]);
        if (out_cfg->linked_apps[p].count > CFW_MAX_LINKED_APPS_PER_PROFILE) {
            out_cfg->linked_apps[p].count = CFW_MAX_LINKED_APPS_PER_PROFILE;
        }
        for (uint32_t a = 0U; a < CFW_MAX_LINKED_APPS_PER_PROFILE; ++a) {
            if (out_cfg->linked_apps[p].lengths[a] > CFW_LINKED_APP_PB_MAX) {
                out_cfg->linked_apps[p].lengths[a] = CFW_LINKED_APP_PB_MAX;
            }
        }
    }

#if defined(CFW_USB_FORCE_8K) && CFW_USB_FORCE_8K
    out_cfg->polling_rate_hz = 8000U;
    out_cfg->hs_mode = 1U;
    out_cfg->usb_force_fs = 0U;
#endif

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
    if (cfg->linked_profile_count > CFW_MAX_LINKED_PROFILES) {
        cfg->linked_profile_count = CFW_MAX_LINKED_PROFILES;
    }
    if (cfg->sensor_cfg_len > CFW_SENSOR_CFG_MAX) {
        cfg->sensor_cfg_len = CFW_SENSOR_CFG_MAX;
    }
    if (cfg->global_settings_len > CFW_GLOBAL_SETTINGS_MAX) {
        cfg->global_settings_len = CFW_GLOBAL_SETTINGS_MAX;
    }
    size_t body_len = offsetof(cfw_config_blob_t, crc32);
    cfg->crc32 = cfw_crc32((const uint8_t *)cfg, body_len);

    const uint8_t *src_bytes = (const uint8_t *)(const void *)cfg;
    size_t sector_count = padded_bytes / CFW_STORAGE_SECTOR_SIZE;
    for (size_t s = 0U; s < sector_count; ++s) {
        uint32_t sector_addr = base_addr + (uint32_t)(s * CFW_STORAGE_SECTOR_SIZE);
        size_t sector_off = s * CFW_STORAGE_SECTOR_SIZE;
        size_t valid_bytes = (sector_off < total_size) ? (total_size - sector_off) : 0U;
        if (valid_bytes > CFW_STORAGE_SECTOR_SIZE) {
            valid_bytes = CFW_STORAGE_SECTOR_SIZE;
        }

        /* 智慧差分檢查：以 256 B 小緩衝比對目前 Flash 內容，未變更的 Sector 直接跳過擦寫，
         * 將 Wootility 單次存檔耗時由 ~600 ms 降至 ~40 ms 並延長 10 倍 Flash 壽命 */
        bool dirty = true;
        if (ops->read != NULL) {
            dirty = false;
            uint8_t cur_chunk[256];
            for (size_t off = 0U; off < valid_bytes; off += sizeof(cur_chunk)) {
                size_t chunk_len = valid_bytes - off;
                if (chunk_len > sizeof(cur_chunk)) {
                    chunk_len = sizeof(cur_chunk);
                }
                if (ops->read(sector_addr + (uint32_t)off, cur_chunk, chunk_len, ops->user_ctx) !=
                        0 ||
                    memcmp(cur_chunk, &src_bytes[sector_off + off], chunk_len) != 0) {
                    dirty = true;
                    break;
                }
            }
        }
        if (!dirty) {
            continue;
        }

        if (ops->erase_sector(sector_addr, ops->user_ctx) != 0) {
            return CFW_STORAGE_ERR_IO;
        }
        /* 以 32-bit word 為單位僅寫入本 Sector 內有效資料（最後一 word 不足 4B 補 0xFF） */
        size_t full_words = valid_bytes / 4U;
        if (full_words > 0U) {
            if (ops->write_words(sector_addr,
                                 (const uint32_t *)(const void *)&src_bytes[sector_off], full_words,
                                 ops->user_ctx) != 0) {
                return CFW_STORAGE_ERR_IO;
            }
        }
        size_t rem = valid_bytes % 4U;
        if (rem > 0U) {
            uint8_t tail[4] = {0xFFU, 0xFFU, 0xFFU, 0xFFU};
            memcpy(tail, &src_bytes[sector_off + full_words * 4U], rem);
            uint32_t tail_word = 0xFFFFFFFFUL;
            memcpy(&tail_word, tail, sizeof(tail_word));
            if (ops->write_words(sector_addr + (uint32_t)(full_words * 4U), &tail_word, 1U,
                                 ops->user_ctx) != 0) {
                return CFW_STORAGE_ERR_IO;
            }
        }
    }

    return CFW_STORAGE_OK;
}
