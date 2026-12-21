/*
 * Artery AT32F405 類比磁軸矩陣掃描驅動（RY5088 參考線路）
 *
 * 硬體接腳：
 *   - ADC1 CH2 / PA2  : 類比多工器輸出
 *   - PA4 / PA5 / PA6 : 欄計數器 Reset / Clock / Strobe
 *   - PC6 / PC7 / PC8 : 3-bit 列多工器位址 A0..A2
 *   - PF7             : 感測器／多工器使能（輸出高電位）
 */

#include "at32f402_405.h"
#include "bsp.h"

#define PA_RESET GPIO_PINS_4
#define PA_CLOCK GPIO_PINS_5
#define PA_STROBE GPIO_PINS_6

#define PC_A0 GPIO_PINS_6
#define PC_A1 GPIO_PINS_7
#define PC_A2 GPIO_PINS_8

#define PF_EN GPIO_PINS_7

static void settle_delay(volatile uint32_t cycles) {
    while (cycles > 0UL) {
        cycles--;
        __NOP();
    }
}

static void select_row_mux(uint8_t row) {
    if ((row & 1U) != 0U) {
        GPIOC->scr = PC_A0;
    } else {
        GPIOC->clr = PC_A0;
    }
    if ((row & 2U) != 0U) {
        GPIOC->scr = PC_A1;
    } else {
        GPIOC->clr = PC_A1;
    }
    if ((row & 4U) != 0U) {
        GPIOC->scr = PC_A2;
    } else {
        GPIOC->clr = PC_A2;
    }
}

static void select_column(uint8_t col) {
    GPIOA->scr = PA_RESET;
    GPIOA->scr = PA_STROBE;
    GPIOC->clr = PC_A0 | PC_A1 | PC_A2;
    for (uint8_t step = 0U; step <= col; ++step) {
        GPIOA->scr = PA_CLOCK;
        GPIOA->clr = PA_RESET;
        GPIOA->clr = PA_CLOCK;
    }
    GPIOA->clr = PA_STROBE;
    settle_delay(CFW_MATRIX_SETTLE_COL_CYCLES);
}

static void complete_column_sweep(uint8_t col) {
    uint8_t rem = (uint8_t)(CFW_MATRIX_COLS - col);
    GPIOA->scr = PA_STROBE;
    GPIOC->clr = PC_A0 | PC_A1 | PC_A2;
    for (uint8_t i = 0U; i < rem; ++i) {
        GPIOA->scr = PA_CLOCK;
        GPIOA->clr = PA_RESET;
        GPIOA->clr = PA_CLOCK;
    }
}

static uint16_t sample_adc1_ch2(void) {
    adc_ordinary_software_trigger_enable(ADC1, TRUE);
    uint32_t timeout = 100000UL;
    while (adc_flag_get(ADC1, ADC_CCE_FLAG) == RESET && timeout > 0UL) {
        timeout--;
    }
    return adc_ordinary_conversion_data_get(ADC1);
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

    /* PA4/PA5/PA6 欄計數器推挽輸出 */
    gi.gpio_pins = PA_RESET | PA_CLOCK | PA_STROBE;
    gi.gpio_mode = GPIO_MODE_OUTPUT;
    gi.gpio_out_type = GPIO_OUTPUT_PUSH_PULL;
    gi.gpio_drive_strength = GPIO_DRIVE_STRENGTH_STRONGER;
    gpio_init(GPIOA, &gi);
    GPIOA->clr = PA_RESET | PA_CLOCK | PA_STROBE;

    /* PC6/PC7/PC8 列多工器推挽輸出 */
    gi.gpio_pins = PC_A0 | PC_A1 | PC_A2;
    gpio_init(GPIOC, &gi);
    GPIOC->clr = PC_A0 | PC_A1 | PC_A2;

    /* PF7 感測器使能輸出高電位，並等待供電電容穩定 */
    gi.gpio_pins = PF_EN;
    gpio_init(GPIOF, &gi);
    GPIOF->scr = PF_EN;
    bsp_delay_ms(10UL);

    /* ADC1 初始化：12-bit 單次軟體觸發轉換（216 MHz / 8 = 27 MHz） */
    adc_clock_div_set(ADC_DIV_8);

    adc_base_default_para_init(&adc_base);
    adc_base.sequence_mode = FALSE;
    adc_base.repeat_mode = FALSE;
    adc_base.data_align = ADC_RIGHT_ALIGNMENT;
    adc_base.ordinary_channel_length = 1U;
    adc_base_config(ADC1, &adc_base);

    adc_ordinary_channel_set(ADC1, ADC_CHANNEL_2, 1U, ADC_SAMPLETIME_13_5);
    adc_ordinary_conversion_trigger_set(ADC1, ADC12_ORDINARY_TRIG_SOFTWARE, TRUE);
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
}

void bsp_keyscan_scan(uint16_t out_raw[CFW_MATRIX_SITES]) {
    if (out_raw == NULL) {
        return;
    }
    for (uint8_t col = 0U; col < CFW_MATRIX_COLS; ++col) {
        select_column(col);
        for (uint8_t row = 0U; row < CFW_MATRIX_ROWS; ++row) {
            select_row_mux(row);
            settle_delay(CFW_MATRIX_SETTLE_MUX_CYCLES);
            out_raw[(uint32_t)col * CFW_MATRIX_ROWS + row] = sample_adc1_ch2();
        }
        complete_column_sweep(col);
    }
}
