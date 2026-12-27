#ifndef CFW_HALL_H
#define CFW_HALL_H

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * 磁軸（Hall-Effect / TMR）低延遲行程、自動校準、Rapid Trigger 與類比曲線引擎
 * （100% 硬體無關，熱路徑零 32-bit 除法）
 *
 * 所有距離單位皆採「百分之一毫米（cmm，0.01 mm）」，例如：
 *   - 10  cmm = 0.10 mm（60HE v2 最低觸發點）
 *   - 200 cmm = 2.00 mm
 *   - 400 cmm = 4.00 mm（標準滿行程）
 */

/* 熱路徑 SRAM 零等待執行巨集（僅於 AT32F405 目標板啟用，主機測試保持空白） */
#ifndef CFW_RAMFUNC
#if defined(CFW_USE_RAMFUNC)
#define CFW_RAMFUNC __attribute__((section(".RamFunc")))
#else
#define CFW_RAMFUNC
#endif
#endif

#define CFW_ANALOG_CURVE_POINTS 4U
#define CFW_MAX_ANALOG_CURVES 4U
#define CFW_ANALOG_CURVE_LUT_SIZE 65U

/* 預設類比曲線編號（對應 Wooting 60HE v2 / Wootility 類比曲線槽位） */
typedef enum {
    CFW_CURVE_LINEAR = 0,
    CFW_CURVE_AGGRESSIVE = 1,
    CFW_CURVE_SLOW = 2,
    CFW_CURVE_CUSTOM = 3,
} cfw_analog_curve_id_t;

typedef struct {
    uint16_t x_cmm; /* 物理行程節點（0..400 cmm，須遞增） */
    uint8_t y_u8;   /* 對應類比輸出（0..255） */
    uint8_t reserved;
} cfw_analog_curve_point_t;

typedef struct {
    cfw_analog_curve_point_t points[CFW_ANALOG_CURVE_POINTS];
} cfw_analog_curve_t;

/* 預烘焙 65 點類比曲線查表（覆蓋 0..full_travel，每格 1/64 滿行程，熱路徑 O(1) 零除法） */
typedef struct {
    uint8_t y[CFW_ANALOG_CURVE_LUT_SIZE];
    uint16_t baked_full_cmm;
    bool valid;
} cfw_analog_curve_lut_t;

typedef struct {
    uint16_t full_travel_cmm;     /* 滿行程（cmm，預設 400） */
    uint16_t actuation_cmm;       /* 觸發深度（cmm，10..400） */
    uint16_t release_cmm;         /* 非 RT 模式釋放深度（cmm） */
    uint16_t rt_press_cmm;        /* Rapid Trigger 再觸發靈敏度（cmm，最低 5 = 0.05 mm） */
    uint16_t rt_release_cmm;      /* Rapid Trigger 釋放靈敏度（cmm，最低 5 = 0.05 mm） */
    uint16_t top_deadzone_cmm;    /* 頂部死區（低於此值一律歸零） */
    uint16_t bottom_deadzone_cmm; /* 底部死區（高於 full - bdz 一律視為壓底） */
    uint8_t curve_id;             /* 類比輸出曲線編號（0..CFW_MAX_ANALOG_CURVES-1） */
    bool rapid_trigger_enable;    /* 是否啟用 Rapid Trigger */
    bool continuous_rt;           /* 是否啟用連續 Rapid Trigger */
} cfw_hall_config_t;

typedef struct {
    uint16_t baseline_adc;     /* 未按下時的基準 ADC 讀值 */
    uint16_t bottom_adc;       /* 壓到底時的極值 ADC 讀值 */
    uint32_t inv_span_q16;     /* 快取：(full_travel << 16) / span，供零除法熱路徑 */
    uint32_t inv_full_400_q16; /* 快取：(400 << 16) / full_travel，供非 400mm 軸線性化零除法 */
    uint32_t inv_eff_span_q16; /* 快取：(full_travel << 16) / (full - top - bottom)，供死區零除法 */
    uint16_t cached_span;      /* 快取時對應的 ADC span */
    uint16_t cached_full_cmm;  /* 快取時對應的滿行程 */
    uint16_t cached_top_dz;    /* 死區快取對應的頂部死區 */
    uint16_t cached_bottom_dz; /* 死區快取對應的底部死區 */
    uint16_t rest_zero_delta;  /* 保守靜止零行程門檻（delta <= 此值保證經線性化仍 <= top_dz） */
    uint16_t nominal_span;     /* 開機／出廠基準滿行程跨度（供溫度與 VDDA 跨度係數縮放） */
    uint16_t steady_ref_adc;   /* 單鍵雙向穩態慢追蹤參考讀值 */
    uint8_t above_base_cnt;    /* 連續超出靜止基準幀數（防隨機正向雜訊峰值拉高基線） */
    uint8_t steady_below_cnt;  /* 連續微幅低於基準且靜止紋絲不動之視窗數（每窗 250ms） */
    bool press_decreases;      /* true 表示按下時 ADC 讀值下降 */
    bool initialized;          /* 是否已由實機首筆樣本完成動態基準初始化 */
} cfw_hall_calibration_t;

/* 磁軸雙向溫度與供電壓降補償執行期上下文（純硬體無關，低頻 250ms/1s 背景更新） */
typedef struct {
    int16_t ref_temp_c_x10;       /* 開機基準晶片溫度（0.1 °C） */
    int16_t cur_temp_c_x10;       /* 目前平滑晶片溫度（0.1 °C） */
    uint16_t ref_vdda_mv;         /* 開機基準 VDDA 供電電壓（mV） */
    uint16_t cur_vdda_mv;         /* 目前平滑 VDDA 供電電壓（mV） */
    int16_t common_shift_lsb;     /* 累計共模零點雙向溫漂補償量（LSB） */
    uint16_t span_scale_permille; /* 目前滿行程跨度溫壓縮放係數（千分比，1000 = 100.0%） */
    uint32_t update_count;        /* 累計執行溫補週期次數 */
    bool sensors_primed;          /* 是否已完成首筆 MCU 溫度／VDDA 基準建立 */
} cfw_hall_thermal_ctx_t;

typedef struct {
    uint16_t filtered_adc; /* 自適應低延遲濾波後 ADC 讀值 */
    uint16_t raw_prev1;    /* 前 1 幀原始 ADC（3-point median 脈衝雜訊濾波） */
    uint16_t raw_prev2;    /* 前 2 幀原始 ADC（3-point median 脈衝雜訊濾波） */
    uint16_t travel_cmm;   /* 當前估算有效行程（0 .. full_travel_cmm） */
    uint16_t extremum_cmm; /* Rapid Trigger 追蹤之波峰／波谷極值 */
    uint8_t analog_u8;     /* 經 Analog Curve 映射後之 8-bit 類比深度（0..255） */
    bool filter_primed;    /* 濾波器是否已完成首筆初始化 */
    bool pressed;          /* 當前邏輯觸發狀態 */
    bool rt_active;        /* Rapid Trigger 區間是否已啟動 */
} cfw_hall_key_state_t;

/* 取得板級預設磁軸設定 */
void cfw_hall_config_default(cfw_hall_config_t *cfg);

/* 載入預設 4 條類比曲線（Linear / Aggressive / Slow / Custom） */
void cfw_hall_curves_load_defaults(cfw_analog_curve_t curves[CFW_MAX_ANALOG_CURVES]);

/* 依 4 控制點分段線性曲線將行程（cmm）映射為 0..255 類比值 */
uint8_t cfw_hall_eval_curve(const cfw_analog_curve_t *curve, uint16_t travel_cmm,
                            uint16_t full_travel_cmm);

/* 預烘焙 65 點類比曲線查表（於切換 Profile 或更新曲線時呼叫一次） */
void cfw_hall_curve_bake_lut(const cfw_analog_curve_t *curve, uint16_t full_travel_cmm,
                             cfw_analog_curve_lut_t *out_lut);

/* 使用預烘焙 65 點查表執行 O(1) 零除法類比曲線映射 */
uint8_t cfw_hall_eval_curve_lut(const cfw_analog_curve_lut_t *lut, uint16_t travel_cmm,
                                uint16_t full_travel_cmm, uint32_t inv_full_400_q16);

/* 初始化單鍵狀態結構 */
void cfw_hall_state_init(cfw_hall_key_state_t *state);

/* 初始化動態校準結構 */
void cfw_hall_cal_init(cfw_hall_calibration_t *cal, bool press_decreases);

/* 以開機暖機平均樣本直接建立穩定靜止基準與預填 Q16 零除法快取 */
void cfw_hall_cal_seed_baseline(cfw_hall_calibration_t *cal, uint16_t avg_raw_adc,
                                uint16_t assumed_span, uint16_t full_travel_cmm);

/* 手動刷新 Q16 零除法快取（於基準或底端更新時自動呼叫） */
void cfw_hall_cal_refresh_cache(cfw_hall_calibration_t *cal, uint16_t full_travel_cmm);

/* 以最新原始 ADC 樣本更新動態基準漂移與底端極值 */
void cfw_hall_cal_track(cfw_hall_calibration_t *cal, uint16_t raw_adc, uint16_t assumed_span,
                        uint16_t noise_band);

/* 自適應低延遲濾波：小雜訊平滑、大位移立即直通零延遲（filter_shift=0 表示完全直通） */
uint16_t cfw_hall_filter_adc(cfw_hall_key_state_t *state, uint16_t raw_adc, uint8_t filter_shift,
                             uint16_t noise_band);

/* 依校準資料將原始 12-bit ADC 讀值轉換為正規化行程（cmm，快取命中時 0 次除法） */
uint16_t cfw_hall_adc_to_travel_cmm(uint16_t raw_adc, const cfw_hall_calibration_t *cal,
                                    uint16_t full_travel_cmm);

/* 套用頂部與底部死區後，將原始行程映射為有效行程（0 .. full_travel_cmm） */
uint16_t cfw_hall_apply_deadzone(uint16_t travel_cmm, const cfw_hall_config_t *cfg);

/* 根據最新行程更新按鍵觸發狀態與類比深度，回傳是否按下 */
bool cfw_hall_update(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                     const cfw_hall_config_t *cfg);

/* 根據最新行程與指定類比曲線更新按鍵狀態，回傳是否按下 */
bool cfw_hall_update_with_curve(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                                const cfw_hall_config_t *cfg, const cfw_analog_curve_t *curve);

/* 相容整合介面：自動校準 + ADC 換算 + 死區 + 觸發／RT 更新 */
bool cfw_hall_process_sample(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                             uint16_t raw_adc, const cfw_hall_config_t *cfg, uint16_t assumed_span,
                             uint16_t noise_band);

/* 高效能完整整合介面：含自適應濾波、Q16 零除法換算與 Analog Curve */
bool cfw_hall_process_sample_ex(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                                uint16_t raw_adc, const cfw_hall_config_t *cfg,
                                const cfw_analog_curve_t *curve, uint16_t assumed_span,
                                uint16_t noise_band, uint8_t filter_shift);

/* 極速熱路徑整合介面：接受預烘焙 65 點曲線查表，全管線 0 次 32-bit 除法 */
bool cfw_hall_process_sample_fast(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                                  uint16_t raw_adc, const cfw_hall_config_t *cfg,
                                  const cfw_analog_curve_t *curve,
                                  const cfw_analog_curve_lut_t *curve_lut, uint16_t assumed_span,
                                  uint16_t noise_band, uint8_t filter_shift);

/* 單欄批次磁軸處理（消除每鍵跨檔案 9 參數呼叫與壓棧，內聯靜止快路徑） */
typedef struct {
    cfw_hall_key_state_t *states;
    cfw_hall_calibration_t *cals;
    const cfw_hall_config_t *cfgs;
    const cfw_analog_curve_t *curves;
    const cfw_analog_curve_lut_t *curve_luts;
    const uint16_t *raw_adc_base;
    const uint8_t *site_to_key_base;
    bool *pressed_arr;
    uint16_t *travel_arr;
    uint8_t *analog_arr;
    uint16_t assumed_span;
    uint16_t noise_band;
    uint8_t row_mask;
    uint8_t filter_shift;
    uint8_t key_count;
    bool any_pressed;
    bool pressed_changed;
    bool travel_changed;
} cfw_hall_col_batch_t;

void cfw_hall_process_column_batch(cfw_hall_col_batch_t *batch);

/* 單鍵極速磁軸處理（供 Per-Key ADC/CPU 管線重疊直接於 0.74 µs ADC 轉換空檔執行） */
typedef struct {
    cfw_hall_key_state_t *states;
    cfw_hall_calibration_t *cals;
    const cfw_hall_config_t *cfgs;
    const cfw_analog_curve_t *curves;
    const cfw_analog_curve_lut_t *curve_luts;
    bool *pressed_arr;
    uint16_t *travel_arr;
    uint8_t *analog_arr;
    uint16_t assumed_span;
    uint16_t noise_band;
    uint8_t filter_shift;
    uint8_t key_count;
    bool any_pressed;
    bool pressed_changed;
    bool travel_changed;
} cfw_hall_stream_ctx_t;

void cfw_hall_process_key_stream(cfw_hall_stream_ctx_t *sctx, uint8_t key_idx, uint16_t raw_adc);

/* 初始化磁軸雙向溫漂與 VDDA 補償引擎 */
void cfw_hall_thermal_init(cfw_hall_thermal_ctx_t *tctx);

/*
 * 執行一次低頻（建議每 250 ms）雙向共模溫漂補償 + 單鍵穩態慢追蹤：
 *   - 以全盤未按鍵偏移之中位數即時雙向修正 PCB / RGB 發熱造成的系統性零點漂移
 *   - 單鍵連續 4 秒靜止不動且微幅偏移 (< 12 LSB) 時緩慢雙向收斂，絕不干擾輕壓
 */
/* Fast bulk common-mode power-rail shift guard (safe to run every ~16 ms) */
int16_t cfw_hall_thermal_guard_rail(cfw_hall_thermal_ctx_t *tctx, cfw_hall_calibration_t *cals,
                                    const cfw_hall_key_state_t *states, uint8_t key_count);

int16_t cfw_hall_thermal_track_common(cfw_hall_thermal_ctx_t *tctx, cfw_hall_calibration_t *cals,
                                      const cfw_hall_key_state_t *states, uint8_t key_count);

/*
 * 更新 MCU 內建溫度感測器（0.1 °C）與 VDDA（mV）並對各鍵滿行程跨度執行安全溫壓係數補償
 * （建議每 1 秒於掃描空檔呼叫一次；跨度縮放安全鉗位於 920..1080 千分比）
 */
void cfw_hall_thermal_update_sensors(cfw_hall_thermal_ctx_t *tctx, cfw_hall_calibration_t *cals,
                                     uint8_t key_count, int16_t temp_c_x10, uint16_t vdda_mv);

#ifdef __cplusplus
}
#endif

#endif /* CFW_HALL_H */
