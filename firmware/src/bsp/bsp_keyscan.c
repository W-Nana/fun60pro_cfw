/*
 * Artery AT32F405 極速類比磁軸矩陣掃描驅動（100% 對齊 2304_v309 實機硬體時序）
 *
 * 低延遲管線化最佳化重點：
 *   1. 循序推進欄移位暫存器：每幀只 Reset 1 次、單步 Clock 14 次（滿足 28 ns 脈寬）
 *   2. 依 CFW_BOARD_COL_ROW_MASK[14] 跳過 23 個無按鍵空位，只掃 61 顆有效霍爾感測器
 *   3. 欄供電穩壓（5.0 µs）與單鍵 ADC 轉換空檔重疊執行磁軸核心運算（按鍵級真管線，0 µs 額外運算延遲）
 *   4. 單指令 GPIOC->scr 查表切換列多工器（0.5 µs 穩壓）+ ADC1 @ 27 MHz / 7.5 週期直接輪詢
 *
 * 硬體接腳（經 2304_v309 反組譯實證）：
 *   - ADC1 CH2 / PA2  : 類比多工器輸出
 *   - PA4 / PA5 / PA6 : 欄移位暫存器 Data(Reset) / Clock / Strobe
 *   - PC6 / PC7 / PC8 : 3-bit 列多工器位址 A0..A2
 *   - PF7             : 感測器／多工器使能（Active-Low 推挽輸出低電位）
 */

#include "at32f402_405.h"
#include "bsp.h"
#include "cfw/board_tables.h"
#include "cfw/hall.h"

#define PA_RESET GPIO_PINS_4
#define PA_CLOCK GPIO_PINS_5
#define PA_STROBE GPIO_PINS_6
#define PA_HALL_PWR_EN GPIO_PINS_7

#define PC_PWR_EN_4 GPIO_PINS_4
#define PC_PWR_EN_5 GPIO_PINS_5
#define PC_A0 GPIO_PINS_6
#define PC_A1 GPIO_PINS_7
#define PC_A2 GPIO_PINS_8
#define PC_PWR_EN_14 GPIO_PINS_14
#define PC_MUX_ALL (PC_A0 | PC_A1 | PC_A2)

#define PF_EN GPIO_PINS_7

/* 預編碼 GPIOC->scr 查表（Flash D-Code 獨立匯流排讀取，單條 STR 指令切換列多工器） */
static const uint32_t k_row_mux_scr[6] = {
    ((uint32_t)PC_MUX_ALL << 16),
    (uint32_t)PC_A0 | ((uint32_t)(PC_A1 | PC_A2) << 16),
    (uint32_t)PC_A1 | ((uint32_t)(PC_A0 | PC_A2) << 16),
    (uint32_t)(PC_A0 | PC_A1) | ((uint32_t)PC_A2 << 16),
    (uint32_t)PC_A2 | ((uint32_t)(PC_A0 | PC_A1) << 16),
    (uint32_t)(PC_A0 | PC_A2) | ((uint32_t)PC_A1 << 16),
};

/* AT32F405 ADC 採樣週期查表（0..6 對應 1.5 / 7.5 / 13.5 / 28.5 / 41.5 / 55.5 / 71.5 週期） */
static const adc_sampletime_select_type k_adc_st_map[7] = {
    ADC_SAMPLETIME_1_5,
    ADC_SAMPLETIME_7_5,
    ADC_SAMPLETIME_13_5,
    ADC_SAMPLETIME_28_5,
    ADC_SAMPLETIME_41_5,
    ADC_SAMPLETIME_55_5,
    ADC_SAMPLETIME_71_5,
};

#ifndef CFW_MATRIX_ADC_SAMPLETIME
#define CFW_MATRIX_ADC_SAMPLETIME 1U
#endif

/* 快取 ADC1->ctrl2 | OCSWTRG 常數值，以單條 STR 觸發轉換，消除每鍵 APB2 讀改寫延遲 */
static uint32_t g_adc1_ctrl2_swtrg = 0UL;

static inline void delay_cycles_inline(uint32_t cycles) {
    uint32_t start = DWT->CYCCNT;
    while ((DWT->CYCCNT - start) < cycles) {
        __NOP();
    }
}

static inline void clock_pulse_shift_reg(bool clear_reset) {
    /* 滿足外接移位暫存器最小高電位脈寬與穩定保持（對齊 2304_v309 0x64f0） */
    GPIOA->scr = PA_CLOCK;
    __NOP();
    __NOP();
    __NOP();
    if (clear_reset) {
        GPIOA->clr = PA_RESET;
    }
    __NOP();
    __NOP();
    __NOP();
    GPIOA->clr = PA_CLOCK;
    __NOP();
    __NOP();
    __NOP();
    __NOP();
}

static inline uint16_t sample_adc1_ch2_fast(uint32_t ctrl2_swtrg) {
    ADC1->ctrl2 = ctrl2_swtrg;
    uint32_t timeout = 4096UL;
    while ((ADC1->sts & ADC_CCE_FLAG) == 0UL && timeout > 0UL) {
        timeout--;
    }
    return (uint16_t)(ADC1->odt & 0x0FFFU);
}

static inline bool sample_adc1_slow(uint32_t ctrl2_swtrg, uint16_t *out_raw) {
    ADC1->ctrl2 = ctrl2_swtrg;
    uint32_t timeout = 16384UL;
    while ((ADC1->sts & ADC_CCE_FLAG) == 0UL && timeout > 0UL) {
        timeout--;
    }
    uint16_t raw = (uint16_t)(ADC1->odt & 0x0FFFU);
    if (out_raw != NULL) {
        *out_raw = raw;
    }
    return timeout > 0UL;
}

void bsp_keyscan_init(void) {
    gpio_init_type gi;
    adc_base_config_type adc_base;

    crm_periph_clock_enable(CRM_GPIOA_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOC_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_GPIOF_PERIPH_CLOCK, TRUE);
    crm_periph_clock_enable(CRM_ADC1_PERIPH_CLOCK, TRUE);

    /* PA2 設為類比輸入（ADC1 CH2） */
    gpio_default_para_init(&gi);
    gi.gpio_pins = GPIO_PINS_2;
    gi.gpio_mode = GPIO_MODE_ANALOG;
    gi.gpio_pull = GPIO_PULL_NONE;
    gpio_init(GPIOA, &gi);

    /* PA4/PA5/PA6 欄移位暫存器 + PA7 板級類比電源使能推挽輸出（對齊 2304_v309 0x14866） */
    gi.gpio_pins = PA_RESET | PA_CLOCK | PA_STROBE | PA_HALL_PWR_EN;
    gi.gpio_mode = GPIO_MODE_OUTPUT;
    gi.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gi.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOA, &gi);
    GPIOA->clr = PA_RESET | PA_CLOCK;
    GPIOA->scr = PA_STROBE | PA_HALL_PWR_EN;

    /* PC4/PC5/PC14 板級電源／類比開關使能 + PC6/PC7/PC8 列多工器推挽輸出 */
    gi.gpio_pins = PC_PWR_EN_4 | PC_PWR_EN_5 | PC_PWR_EN_14 | PC_MUX_ALL;
    gpio_init(GPIOC, &gi);
    GPIOC->clr = PC_MUX_ALL;
#if CFW_BOARD_PC45_ACTIVE_LOW
    /* M1 V5 TMR (dev_id=2679 boot @ 0x08017484..0x08017532):
     *   PC4 = LOW in USB wired mode (battery path off; HIGH only on battery)
     *   PC5 = HIGH (5V/LED system rail enable; cleared LOW only in deep sleep @ 0x0801643C)
     *   PC14 = HIGH (analog/co-processor rail enable) */
    GPIOC->clr = PC_PWR_EN_4;
    GPIOC->scr = PC_PWR_EN_5 | PC_PWR_EN_14;
#else
    GPIOC->scr = PC_PWR_EN_4 | PC_PWR_EN_5 | PC_PWR_EN_14;
#endif

    /* PF7 依 2304_v309 (0x12604) 設為推挽輸出並維持低電位（Active-Low 多工致能），等電源穩壓 20 ms */
    gi.gpio_pins = PF_EN;
    gpio_init(GPIOF, &gi);
    GPIOF->clr = PF_EN;
    bsp_delay_ms(20UL);

    /* ADC1 初始化：216 MHz / 8 = 27 MHz（嚴守 28 MHz 規格上限），依板級採樣週期消除列間電容串擾 */
    adc_clock_div_set(ADC_DIV_8);

    adc_base_default_para_init(&adc_base);
    adc_base.sequence_mode = FALSE;
    adc_base.repeat_mode = FALSE;
    adc_base.data_align = ADC_RIGHT_ALIGNMENT;
    adc_base.ordinary_channel_length = 1U;
    adc_base_config(ADC1, &adc_base);

    uint8_t def_st = (CFW_MATRIX_ADC_SAMPLETIME < 7U) ? (uint8_t)CFW_MATRIX_ADC_SAMPLETIME : 1U;
    adc_ordinary_channel_set(ADC1, ADC_CHANNEL_2, 1U, k_adc_st_map[def_st]);
    adc_ordinary_conversion_trigger_set(ADC1, ADC12_ORDINARY_TRIG_SOFTWARE, TRUE);
    /* 開啟 AT32F405 內建晶片溫度感測器 (CH16) 與內部參考電壓 VREFINT (CH17) 供溫壓補償 */
    adc_tempersensor_vintrv_enable(TRUE);
    adc_enable(ADC1, TRUE);

    /* 執行 ADC 內建自動校準（附超時保護避免硬體異常卡死） */
    adc_calibration_init(ADC1);
    uint32_t cal_to = 500000UL;
    while (adc_calibration_init_status_get(ADC1) != RESET && cal_to > 0UL) {
        cal_to--;
    }
    adc_calibration_start(ADC1);
    cal_to = 500000UL;
    while (adc_calibration_status_get(ADC1) != RESET && cal_to > 0UL) {
        cal_to--;
    }
    /* 校準完成後快取單指令軟體觸發值（ctrl2 | OCSWTRG bit 22） */
    g_adc1_ctrl2_swtrg = ADC1->ctrl2 | (1UL << 22);

    /* 先清空外部移位暫存器（送 16 個 0 位元），避免開機殘留多個 1 造成多欄同時導通 */
    GPIOA->clr = PA_RESET;
    GPIOA->scr = PA_STROBE;
    for (uint8_t i = 0U; i < 16U; ++i) {
        clock_pulse_shift_reg(false);
    }
}

/* 執行期可調（純 RAM）掃描時序與微秒內部拆解遙測 */
static cfw_scan_timing_diag_t g_scan_diag = {
    .settle_col_cycles = CFW_MATRIX_SETTLE_COL_CYCLES,
    .settle_mux_cycles = CFW_MATRIX_SETTLE_MUX_CYCLES,
    .adc_sampletime = CFW_MATRIX_ADC_SAMPLETIME,
    .adc_div = 8U,
};

static uint32_t g_perkey_frame_seq = 0UL;

const cfw_scan_timing_diag_t *bsp_keyscan_get_diag(void) {
    return &g_scan_diag;
}

bool bsp_keyscan_set_timing(uint16_t settle_col_cycles, uint16_t settle_mux_cycles,
                            uint8_t adc_sampletime) {
    if (settle_col_cycles < 216U || settle_col_cycles > 4320U || settle_mux_cycles < 43U ||
        settle_mux_cycles > 2160U || adc_sampletime >= 7U) {
        return false;
    }
    g_scan_diag.settle_col_cycles = settle_col_cycles;
    g_scan_diag.settle_mux_cycles = settle_mux_cycles;
    g_scan_diag.adc_sampletime = adc_sampletime;
    g_scan_diag.col_settle_us = 0UL;
    g_scan_diag.col_cb_us = 0UL;
    g_scan_diag.mux_settle_us = 0UL;
    g_scan_diag.adc_conv_us = 0UL;
    g_perkey_frame_seq = 0UL;
    adc_ordinary_channel_set(ADC1, ADC_CHANNEL_2, 1U, k_adc_st_map[adc_sampletime]);
    return true;
}

CFW_RAMFUNC void bsp_keyscan_scan_pipelined(uint16_t out_raw[CFW_MATRIX_SITES],
                                            bsp_col_ready_cb_t on_col_ready, void *ctx) {
    if (out_raw == NULL) {
        return;
    }

    uint32_t settle_col_cyc = g_scan_diag.settle_col_cycles;
    uint32_t settle_mux_cyc = g_scan_diag.settle_mux_cycles;
    uint32_t ctrl2_swtrg = g_adc1_ctrl2_swtrg;
    uint32_t acc_col_settle = 0UL;
    uint32_t acc_col_cb = 0UL;
    uint32_t acc_mux_settle = 0UL;
    uint32_t acc_adc_conv = 0UL;

    /* 循序欄推進：開頭拉高 Reset 送入單一位元 1，逐欄單步右移 */
    GPIOA->scr = PA_RESET | PA_STROBE;
    GPIOC->clr = PC_MUX_ALL;
    __NOP();
    __NOP();

    int8_t pending_col = -1;

    for (uint8_t col = 0U; col < CFW_MATRIX_COLS; ++col) {
        clock_pulse_shift_reg(col == 0U);

        uint8_t row_mask = CFW_BOARD_COL_ROW_MASK[col];
        if (row_mask != 0U) {
            uint8_t first_row = 0U;
            while (((row_mask >> first_row) & 1U) == 0U && first_row < CFW_MATRIX_ROWS) {
                first_row++;
            }
            if (first_row >= CFW_MATRIX_ROWS) {
                continue;
            }

            /* 預先切換第一個有效列並開啟本欄供電 */
            GPIOC->scr = k_row_mux_scr[first_row];
            GPIOA->clr = PA_STROBE;
            uint32_t settle_start = DWT->CYCCNT;

            /* 管線化重疊：利用本欄穩壓空檔運算上一欄按鍵的磁軸核心引擎 */
            if (pending_col >= 0 && on_col_ready != NULL) {
                uint32_t cb_t0 = DWT->CYCCNT;
                on_col_ready((uint8_t)pending_col, ctx);
                acc_col_cb += (DWT->CYCCNT - cb_t0);
                pending_col = -1;
            }

            /* 補足剩餘欄穩壓時間（直接讀 DWT->CYCCNT 零函式呼叫開銷） */
            while ((DWT->CYCCNT - settle_start) < settle_col_cyc) {
                __NOP();
            }
            acc_col_settle += (DWT->CYCCNT - settle_start);

            uint32_t base_site = (uint32_t)col * CFW_MATRIX_ROWS;
            for (uint8_t row = first_row; row < CFW_MATRIX_ROWS; ++row) {
                if (((row_mask >> row) & 1U) == 0U) {
                    continue;
                }
                if (row != first_row) {
                    uint32_t mux_t0 = DWT->CYCCNT;
                    GPIOC->scr = k_row_mux_scr[row];
                    delay_cycles_inline(settle_mux_cyc);
                    acc_mux_settle += (DWT->CYCCNT - mux_t0);
                }
                uint32_t adc_t0 = DWT->CYCCNT;
                out_raw[base_site + row] = sample_adc1_ch2_fast(ctrl2_swtrg);
                acc_adc_conv += (DWT->CYCCNT - adc_t0);
            }
            GPIOA->scr = PA_STROBE;
            pending_col = (int8_t)col;
        }
    }

    /* 移出最後一位元並關閉列多工位址 */
    GPIOC->clr = PC_MUX_ALL;
    clock_pulse_shift_reg(false);
    clock_pulse_shift_reg(false);

    /* 處理最後一欄的磁軸核心運算 */
    if (pending_col >= 0 && on_col_ready != NULL) {
        uint32_t cb_t0 = DWT->CYCCNT;
        on_col_ready((uint8_t)pending_col, ctx);
        acc_col_cb += (DWT->CYCCNT - cb_t0);
    }

    /* 零除法將週期數轉為微秒（216 MHz 編譯期常數除法自動轉乘移） */
    g_scan_diag.col_settle_us = acc_col_settle / 216UL;
    g_scan_diag.col_cb_us = acc_col_cb / 216UL;
    g_scan_diag.mux_settle_us = acc_mux_settle / 216UL;
    g_scan_diag.adc_conv_us = acc_adc_conv / 216UL;
}

void bsp_keyscan_scan(uint16_t out_raw[CFW_MATRIX_SITES]) {
    bsp_keyscan_scan_pipelined(out_raw, NULL, NULL);
}

/*
 * 按鍵級 ADC/CPU 真管線重疊掃描：
 *   - 嚴格僅於「啟動本鍵 ADC1 硬體轉換（0.74 µs = 160 cycles）」與「欄穩壓（5.0 µs）」空檔中
 *     並行消化上一鍵磁軸核心運算，絕不佔用極短的列 MUX 穩壓（0.5 µs）時間窗！
 *   - 僅每 64 幀採集一次 4 段細分 DWT 遙測，將其餘 63 幀的每鍵 DWT 讀寫開銷徹底歸零。
 */
CFW_RAMFUNC void bsp_keyscan_scan_perkey_pipelined(uint16_t out_raw[CFW_MATRIX_SITES],
                                                   bsp_key_ready_cb_t on_key_ready, void *ctx) {
    if (out_raw == NULL) {
        return;
    }

    uint32_t settle_col_cyc = g_scan_diag.settle_col_cycles;
    uint32_t settle_mux_cyc = g_scan_diag.settle_mux_cycles;
    uint32_t ctrl2_swtrg = g_adc1_ctrl2_swtrg;
    bool profile_this_frame = ((g_perkey_frame_seq++ & 0x3FUL) == 0UL);
    uint32_t acc_col_settle = 0UL;
    uint32_t acc_key_cb = 0UL;
    uint32_t acc_mux_settle = 0UL;
    uint32_t acc_adc_wait = 0UL;

    GPIOA->scr = PA_RESET | PA_STROBE;
    GPIOC->clr = PC_MUX_ALL;
    __NOP();
    __NOP();

    uint8_t pending_key = CFW_INVALID_INDEX;
    uint16_t pending_raw = 0U;

    for (uint8_t col = 0U; col < CFW_MATRIX_COLS; ++col) {
        clock_pulse_shift_reg(col == 0U);

        uint8_t row_mask = CFW_BOARD_COL_ROW_MASK[col];
        if (row_mask == 0U) {
            continue;
        }
        uint8_t first_row = 0U;
        while (((row_mask >> first_row) & 1U) == 0U && first_row < CFW_MATRIX_ROWS) {
            first_row++;
        }
        if (first_row >= CFW_MATRIX_ROWS) {
            continue;
        }

        /* 切換第一列並開啟本欄供電；趁 5.0 µs 欄穩壓空檔消化上一欄最後一鍵 */
        GPIOC->scr = k_row_mux_scr[first_row];
        GPIOA->clr = PA_STROBE;
        uint32_t settle_start = DWT->CYCCNT;

        if (pending_key < CFW_MATRIX_KEY_COUNT && on_key_ready != NULL) {
            uint32_t cb_t0 = profile_this_frame ? DWT->CYCCNT : 0UL;
            on_key_ready(pending_key, pending_raw, ctx);
            if (profile_this_frame) {
                acc_key_cb += (DWT->CYCCNT - cb_t0);
            }
            pending_key = CFW_INVALID_INDEX;
        }

        while ((DWT->CYCCNT - settle_start) < settle_col_cyc) {
            __NOP();
        }
        if (profile_this_frame) {
            acc_col_settle += (DWT->CYCCNT - settle_start);
        }

        uint32_t base_site = (uint32_t)col * CFW_MATRIX_ROWS;
        for (uint8_t row = first_row; row < CFW_MATRIX_ROWS; ++row) {
            if (((row_mask >> row) & 1U) == 0U) {
                continue;
            }
            if (row != first_row) {
                /* 純淨列 MUX 穩壓（不插入磁軸回呼，保留最短 0.5 µs 切換視窗） */
                uint32_t mux_t0 = DWT->CYCCNT;
                GPIOC->scr = k_row_mux_scr[row];
                while ((DWT->CYCCNT - mux_t0) < settle_mux_cyc) {
                    __NOP();
                }
                if (profile_this_frame) {
                    acc_mux_settle += (DWT->CYCCNT - mux_t0);
                }
            }

            /* 單指令啟動本鍵 ADC1 硬體轉換，100% 重疊消化上一鍵磁軸核心運算！ */
            uint32_t adc_t0 = profile_this_frame ? DWT->CYCCNT : 0UL;
            ADC1->ctrl2 = ctrl2_swtrg;
            if (pending_key < CFW_MATRIX_KEY_COUNT && on_key_ready != NULL) {
                uint32_t cb_t0 = profile_this_frame ? DWT->CYCCNT : 0UL;
                on_key_ready(pending_key, pending_raw, ctx);
                if (profile_this_frame) {
                    acc_key_cb += (DWT->CYCCNT - cb_t0);
                }
                pending_key = CFW_INVALID_INDEX;
            }
            uint32_t timeout = 4096UL;
            while ((ADC1->sts & ADC_CCE_FLAG) == 0UL && timeout > 0UL) {
                timeout--;
            }
            uint16_t raw = (uint16_t)(ADC1->odt & 0x0FFFU);
            if (profile_this_frame) {
                acc_adc_wait += (DWT->CYCCNT - adc_t0);
            }

            uint32_t site = base_site + row;
            out_raw[site] = raw;
            pending_key = CFW_BOARD_SITE_TO_KEY[site];
            pending_raw = raw;
        }
        GPIOA->scr = PA_STROBE;
    }

    /* 移出最後一位元並關閉列多工位址 */
    GPIOC->clr = PC_MUX_ALL;
    clock_pulse_shift_reg(false);
    clock_pulse_shift_reg(false);

    /* 處理全盤最後一鍵 */
    if (pending_key < CFW_MATRIX_KEY_COUNT && on_key_ready != NULL) {
        uint32_t cb_t0 = profile_this_frame ? DWT->CYCCNT : 0UL;
        on_key_ready(pending_key, pending_raw, ctx);
        if (profile_this_frame) {
            acc_key_cb += (DWT->CYCCNT - cb_t0);
        }
    }

    if (profile_this_frame) {
        g_scan_diag.col_settle_us = acc_col_settle / 216UL;
        g_scan_diag.col_cb_us = acc_key_cb / 216UL;
        g_scan_diag.mux_settle_us = acc_mux_settle / 216UL;
        g_scan_diag.adc_conv_us = acc_adc_wait / 216UL;
    }
}

bool bsp_keyscan_read_mcu_sensors(int16_t *out_temp_c_x10, uint16_t *out_vdda_mv) {
    if (out_temp_c_x10 == NULL || out_vdda_mv == NULL) {
        return false;
    }
    uint32_t ctrl2_swtrg = g_adc1_ctrl2_swtrg;

    /* 1. 清除可能殘留的 CCE 旗標，暫切 ADC_DIV_16 (13.5 MHz) 使 239.5 週期達 17.74 µs
     *    （符合 AT32F405 內部溫度與 VREFINT 感測器 >= 17.1 µs 官方採樣時間規範），
     *    切通道後各丟棄 1 次啞轉換以徹底充飽採樣電容 */
    (void)ADC1->odt;
    adc_clock_div_set(ADC_DIV_16);

    uint16_t vref_raw = 0U;
    uint16_t temp_raw = 0U;
    adc_ordinary_channel_set(ADC1, ADC_CHANNEL_17, 1U, ADC_SAMPLETIME_239_5);
    bool vref_ok = sample_adc1_slow(ctrl2_swtrg, NULL) && sample_adc1_slow(ctrl2_swtrg, &vref_raw);

    adc_ordinary_channel_set(ADC1, ADC_CHANNEL_16, 1U, ADC_SAMPLETIME_239_5);
    bool temp_ok = sample_adc1_slow(ctrl2_swtrg, NULL) && sample_adc1_slow(ctrl2_swtrg, &temp_raw);

    /* 2. 無論成功或超時皆立即切回 ADC_DIV_8 (27 MHz)、磁軸通道 CH2 與原採樣週期，並清電容 */
    adc_clock_div_set(ADC_DIV_8);
    uint8_t st_idx = (g_scan_diag.adc_sampletime < 7U) ? g_scan_diag.adc_sampletime : 1U;
    adc_ordinary_channel_set(ADC1, ADC_CHANNEL_2, 1U, k_adc_st_map[st_idx]);
    (void)sample_adc1_ch2_fast(ctrl2_swtrg);

    if (!vref_ok || !temp_ok || vref_raw < 800U || vref_raw > 2500U) {
        return false;
    }
    /* Artery AT32F405 官方換算公式：VDDA(mV) = 1200 * 4095 / vref_raw */
    uint32_t vdda_mv = (1200UL * 4095UL + (uint32_t)(vref_raw >> 1)) / (uint32_t)vref_raw;
    if (vdda_mv < 2400UL || vdda_mv > 3800UL) {
        return false;
    }

    /*
     * Artery AT32F405 官方溫度公式：
     *   T(°C) = (0.490 - V_sense) / (-0.00169) + 25 = 25 + (V_sense - 0.490) / 0.00169
     *   換成純 32-bit 整數 0.1 °C（拆商餘徹底杜絕 temp_raw * vdda_mv * 1000 溢位且不需 64-bit 除法）
     */
    uint32_t prod = (uint32_t)temp_raw * vdda_mv;
    uint32_t v_temp_uv = (prod / 4095UL) * 1000UL + ((prod % 4095UL) * 1000UL + 2047UL) / 4095UL;
    int32_t temp_x10 = 250 + (((int32_t)v_temp_uv - 490000) / 169);
    /* 超出晶片物理工作溫度區間（-40..+125°C）視為異常樣本直接捨棄，避免污染溫補 EMA */
    if (temp_x10 < -400 || temp_x10 > 1250) {
        return false;
    }
    *out_temp_c_x10 = (int16_t)temp_x10;
    *out_vdda_mv = (uint16_t)vdda_mv;
    return true;
}

/*
 * Hardware Quadrature Rotary Encoder + Press Button
 * (M1 V5 TMR dev_id=2679: A=PB2, B=PB12 @ 0x08019178, Press=PB10 @ 0x080192C8)
 * Non-blocking polling inside the 8000 Hz main loop: zero interrupts, zero scan jitter.
 */
#if CFW_BOARD_HAS_ENCODER
static uint8_t g_enc_prev_ab = 3U;
static int8_t g_enc_accum = 0;
static bool g_enc_btn_down = false;
static uint32_t g_enc_btn_edge_ms = 0UL;

void bsp_encoder_init(void) {
    gpio_init_type gi;
    crm_periph_clock_enable(CRM_GPIOB_PERIPH_CLOCK, TRUE);
    gpio_default_para_init(&gi);
    gi.gpio_pins = GPIO_PINS_2 | GPIO_PINS_10 | GPIO_PINS_12;
    gi.gpio_mode = GPIO_MODE_INPUT;
    gi.gpio_pull = GPIO_PULL_UP;
    gpio_init(GPIOB, &gi);
    uint32_t idt = GPIOB->idt;
    g_enc_prev_ab = (uint8_t)(((idt & GPIO_PINS_2) ? 1U : 0U) | ((idt & GPIO_PINS_12) ? 2U : 0U));
    g_enc_accum = 0;
    g_enc_btn_down = ((idt & GPIO_PINS_10) == 0UL);
    g_enc_btn_edge_ms = 0UL;
}

int8_t bsp_encoder_poll(void) {
    /* Exact direction verified from 2679_v402 TBB @ 0x080191B6:
     * idx=8 (10->00) = CW (+1 Vol Up), idx=4 (01->00) = CCW (-1 Vol Down) */
    static const int8_t k_qtab[16] = {
        0,  1, -1,  0,
       -1,  0,  0,  1,
        1,  0,  0, -1,
        0, -1,  1,  0,
    };
    uint32_t idt = GPIOB->idt;
    uint8_t ab = (uint8_t)(((idt & GPIO_PINS_2) ? 1U : 0U) | ((idt & GPIO_PINS_12) ? 2U : 0U));
    if (ab == g_enc_prev_ab) {
        return 0;
    }
    uint8_t idx = (uint8_t)((g_enc_prev_ab << 2) | ab);
    g_enc_prev_ab = ab;
    g_enc_accum = (int8_t)(g_enc_accum + k_qtab[idx]);
    if (g_enc_accum >= 2) {
        g_enc_accum = 0;
        return 1;
    }
    if (g_enc_accum <= -2) {
        g_enc_accum = 0;
        return -1;
    }
    return 0;
}

bool bsp_encoder_poll_button(uint32_t now_ms) {
    bool raw_down = ((GPIOB->idt & GPIO_PINS_10) == 0UL);
    if (raw_down == g_enc_btn_down) {
        return false;
    }
    if ((now_ms - g_enc_btn_edge_ms) < 15UL) {
        return false;
    }
    g_enc_btn_edge_ms = now_ms;
    g_enc_btn_down = raw_down;
    return raw_down;
}
#else
void bsp_encoder_init(void) {}
int8_t bsp_encoder_poll(void) { return 0; }
bool bsp_encoder_poll_button(uint32_t now_ms) {
    (void)now_ms;
    return false;
}
#endif
