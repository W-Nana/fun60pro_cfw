#ifndef CFW_HALL_H
#define CFW_HALL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 磁軸（Hall-Effect / TMR）按鍵行程、自動校準與 Rapid Trigger 引擎（100% 硬體無關）
 *
 * 所有距離單位皆採「百分之一毫米（cmm，0.01 mm）」，例如：
 *   - 200 cmm = 2.00 mm
 *   - 400 cmm = 4.00 mm（標準滿行程）
 */

typedef struct {
    uint16_t full_travel_cmm;     /* 滿行程（cmm） */
    uint16_t actuation_cmm;       /* 觸發深度（cmm） */
    uint16_t release_cmm;         /* 非 RT 模式釋放深度（cmm） */
    uint16_t rt_press_cmm;        /* Rapid Trigger 再觸發靈敏度（cmm） */
    uint16_t rt_release_cmm;      /* Rapid Trigger 釋放靈敏度（cmm） */
    uint16_t top_deadzone_cmm;    /* 頂部死區（低於此值一律歸零） */
    uint16_t bottom_deadzone_cmm; /* 底部死區（高於 full - bdz 一律視為壓底） */
    bool rapid_trigger_enable;    /* 是否啟用 Rapid Trigger */
    bool continuous_rt;           /* 是否啟用連續 Rapid Trigger */
} cfw_hall_config_t;

typedef struct {
    uint16_t baseline_adc; /* 未按下時的基準 ADC 讀值 */
    uint16_t bottom_adc;   /* 壓到底時的極值 ADC 讀值 */
    bool press_decreases;  /* true 表示按下時 ADC 讀值下降 */
    bool initialized;      /* 是否已由實機首筆樣本完成動態基準初始化 */
} cfw_hall_calibration_t;

typedef struct {
    uint16_t travel_cmm;   /* 當前估算行程（0 .. full_travel_cmm） */
    uint16_t extremum_cmm; /* Rapid Trigger 追蹤之波峰／波谷極值 */
    uint8_t analog_u8;     /* 正規化 8-bit 類比深度（0..255，供 Wooting Analog SDK） */
    bool pressed;          /* 當前邏輯觸發狀態 */
    bool rt_active;        /* Rapid Trigger 區間是否已啟動 */
} cfw_hall_key_state_t;

/* 取得板級預設磁軸設定 */
void cfw_hall_config_default(cfw_hall_config_t *cfg);

/* 初始化單鍵狀態結構 */
void cfw_hall_state_init(cfw_hall_key_state_t *state);

/* 初始化動態校準結構 */
void cfw_hall_cal_init(cfw_hall_calibration_t *cal, bool press_decreases);

/* 以最新原始 ADC 樣本更新動態基準漂移與底端極值 */
void cfw_hall_cal_track(cfw_hall_calibration_t *cal, uint16_t raw_adc, uint16_t assumed_span,
                        uint16_t noise_band);

/* 依校準資料將原始 12-bit ADC 讀值轉換為正規化行程（cmm） */
uint16_t cfw_hall_adc_to_travel_cmm(uint16_t raw_adc, const cfw_hall_calibration_t *cal,
                                    uint16_t full_travel_cmm);

/* 套用頂部與底部死區後，將原始行程映射為有效行程（0 .. full_travel_cmm） */
uint16_t cfw_hall_apply_deadzone(uint16_t travel_cmm, const cfw_hall_config_t *cfg);

/* 根據最新行程更新按鍵觸發狀態與 8-bit 類比深度，回傳是否按下 */
bool cfw_hall_update(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                     const cfw_hall_config_t *cfg);

/* 整合步驟：自動追蹤校準 + ADC 換算 + 死區 + 觸發／RT 更新 */
bool cfw_hall_process_sample(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                             uint16_t raw_adc, const cfw_hall_config_t *cfg, uint16_t assumed_span,
                             uint16_t noise_band);

#ifdef __cplusplus
}
#endif

#endif /* CFW_HALL_H */
