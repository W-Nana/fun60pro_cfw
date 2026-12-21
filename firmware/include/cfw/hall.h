#ifndef CFW_HALL_H
#define CFW_HALL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 磁軸（Hall-Effect / TMR）按鍵行程與 Rapid Trigger 引擎
 *
 * 所有距離單位皆採「百分之一毫米（cmm，0.01 mm）」，例如：
 *   - 200 cmm = 2.00 mm
 *   - 400 cmm = 4.00 mm（標準滿行程）
 */

typedef struct {
    uint16_t full_travel_cmm;  /* 滿行程（cmm） */
    uint16_t actuation_cmm;    /* 觸發深度（cmm） */
    uint16_t release_cmm;      /* 非 RT 模式釋放深度（cmm） */
    uint16_t rt_press_cmm;     /* Rapid Trigger 再觸發靈敏度（cmm） */
    uint16_t rt_release_cmm;   /* Rapid Trigger 釋放靈敏度（cmm） */
    bool rapid_trigger_enable; /* 是否啟用 Rapid Trigger */
    bool continuous_rt;        /* 是否啟用連續 Rapid Trigger */
} cfw_hall_config_t;

typedef struct {
    uint16_t baseline_adc; /* 未按下時的基準 ADC 讀值 */
    uint16_t bottom_adc;   /* 壓到底時的極值 ADC 讀值 */
    bool press_decreases;  /* true 表示按下時 ADC 讀值下降 */
} cfw_hall_calibration_t;

typedef struct {
    uint16_t travel_cmm;   /* 當前估算行程（0 .. full_travel_cmm） */
    uint16_t extremum_cmm; /* Rapid Trigger 追蹤之波峰／波谷極值 */
    bool pressed;          /* 當前邏輯觸發狀態 */
    bool rt_active;        /* Rapid Trigger 區間是否已啟動 */
} cfw_hall_key_state_t;

/* 初始化單鍵狀態結構 */
void cfw_hall_state_init(cfw_hall_key_state_t *state);

/* 依校準資料將原始 12-bit ADC 讀值轉換為正規化行程（cmm） */
uint16_t cfw_hall_adc_to_travel_cmm(uint16_t raw_adc, const cfw_hall_calibration_t *cal,
                                    uint16_t full_travel_cmm);

/* 根據最新行程更新按鍵觸發狀態（支援定點觸發與 Rapid Trigger），回傳是否按下 */
bool cfw_hall_update(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                     const cfw_hall_config_t *cfg);

#ifdef __cplusplus
}
#endif

#endif /* CFW_HALL_H */
