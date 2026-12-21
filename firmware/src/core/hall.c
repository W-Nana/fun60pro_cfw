#include "cfw/hall.h"

#include "cfw/board_config.h"

#include <stddef.h>

/* 計算 0..400 cmm -> 0..255 之快速零除法常數：round(255 * 65536 / 400) = 41779 */
#define CFW_INV_400_TO_255_Q16 41780U

static uint16_t calc_span(const cfw_hall_calibration_t *cal) {
    if (cal->press_decreases) {
        return (cal->baseline_adc > cal->bottom_adc)
                   ? (uint16_t)(cal->baseline_adc - cal->bottom_adc)
                   : 0U;
    }
    return (cal->bottom_adc > cal->baseline_adc) ? (uint16_t)(cal->bottom_adc - cal->baseline_adc)
                                                 : 0U;
}

void cfw_hall_config_default(cfw_hall_config_t *cfg) {
    if (cfg == NULL) {
        return;
    }
    cfg->full_travel_cmm = CFW_HALL_FULL_TRAVEL_CMM;
    cfg->actuation_cmm = CFW_HALL_DEFAULT_ACTUATION_CMM;
    cfg->release_cmm = CFW_HALL_DEFAULT_RELEASE_CMM;
    cfg->rt_press_cmm = CFW_HALL_DEFAULT_RT_PRESS_CMM;
    cfg->rt_release_cmm = CFW_HALL_DEFAULT_RT_RELEASE_CMM;
    cfg->top_deadzone_cmm = CFW_HALL_DEFAULT_TOP_DEADZONE_CMM;
    cfg->bottom_deadzone_cmm = CFW_HALL_DEFAULT_BOTTOM_DEADZONE_CMM;
    cfg->curve_id = (uint8_t)CFW_CURVE_LINEAR;
    cfg->rapid_trigger_enable = false;
    cfg->continuous_rt = false;
}

void cfw_hall_curves_load_defaults(cfw_analog_curve_t curves[CFW_MAX_ANALOG_CURVES]) {
    if (curves == NULL) {
        return;
    }
    /* 0: Linear（標準線性） */
    curves[CFW_CURVE_LINEAR].points[0] = (cfw_analog_curve_point_t){0U, 0U, 0U};
    curves[CFW_CURVE_LINEAR].points[1] = (cfw_analog_curve_point_t){130U, 83U, 0U};
    curves[CFW_CURVE_LINEAR].points[2] = (cfw_analog_curve_point_t){270U, 172U, 0U};
    curves[CFW_CURVE_LINEAR].points[3] = (cfw_analog_curve_point_t){400U, 255U, 0U};

    /* 1: Aggressive（前段迅速拉升，適合 FPS/賽車快速滿油門） */
    curves[CFW_CURVE_AGGRESSIVE].points[0] = (cfw_analog_curve_point_t){0U, 0U, 0U};
    curves[CFW_CURVE_AGGRESSIVE].points[1] = (cfw_analog_curve_point_t){80U, 128U, 0U};
    curves[CFW_CURVE_AGGRESSIVE].points[2] = (cfw_analog_curve_point_t){200U, 215U, 0U};
    curves[CFW_CURVE_AGGRESSIVE].points[3] = (cfw_analog_curve_point_t){400U, 255U, 0U};

    /* 2: Slow（前段緩升精細控速，後段再拉滿） */
    curves[CFW_CURVE_SLOW].points[0] = (cfw_analog_curve_point_t){0U, 0U, 0U};
    curves[CFW_CURVE_SLOW].points[1] = (cfw_analog_curve_point_t){180U, 55U, 0U};
    curves[CFW_CURVE_SLOW].points[2] = (cfw_analog_curve_point_t){300U, 145U, 0U};
    curves[CFW_CURVE_SLOW].points[3] = (cfw_analog_curve_point_t){400U, 255U, 0U};

    /* 3: Custom（預設同線性，可透過 Wootility 協定自訂） */
    curves[CFW_CURVE_CUSTOM] = curves[CFW_CURVE_LINEAR];
}

uint8_t cfw_hall_eval_curve(const cfw_analog_curve_t *curve, uint16_t travel_cmm,
                            uint16_t full_travel_cmm) {
    if (full_travel_cmm == 0U || travel_cmm == 0U) {
        return 0U;
    }
    if (travel_cmm >= full_travel_cmm) {
        return 255U;
    }
    if (curve == NULL) {
        if (full_travel_cmm == 400U) {
            uint32_t fast = ((uint32_t)travel_cmm * CFW_INV_400_TO_255_Q16) >> 16;
            return (fast > 255U) ? 255U : (uint8_t)fast;
        }
        uint32_t lin = ((uint32_t)travel_cmm * 255U) / (uint32_t)full_travel_cmm;
        return (lin > 255U) ? 255U : (uint8_t)lin;
    }

    const cfw_analog_curve_point_t *pts = curve->points;
    if (travel_cmm <= pts[0].x_cmm) {
        return pts[0].y_u8;
    }
    for (uint32_t i = 0U; i < (CFW_ANALOG_CURVE_POINTS - 1U); ++i) {
        uint16_t x0 = pts[i].x_cmm;
        uint16_t x1 = pts[i + 1U].x_cmm;
        if (travel_cmm <= x1) {
            if (x1 <= x0) {
                return pts[i + 1U].y_u8;
            }
            int32_t dy = (int32_t)pts[i + 1U].y_u8 - (int32_t)pts[i].y_u8;
            int32_t dx = (int32_t)(x1 - x0);
            int32_t num = (int32_t)(travel_cmm - x0) * dy;
            int32_t val = (int32_t)pts[i].y_u8 + (num / dx);
            if (val < 0) {
                return 0U;
            }
            if (val > 255) {
                return 255U;
            }
            return (uint8_t)val;
        }
    }
    return pts[CFW_ANALOG_CURVE_POINTS - 1U].y_u8;
}

void cfw_hall_state_init(cfw_hall_key_state_t *state) {
    if (state == NULL) {
        return;
    }
    state->filtered_adc = 0U;
    state->travel_cmm = 0U;
    state->extremum_cmm = 0U;
    state->analog_u8 = 0U;
    state->filter_primed = false;
    state->pressed = false;
    state->rt_active = false;
}

void cfw_hall_cal_init(cfw_hall_calibration_t *cal, bool press_decreases) {
    if (cal == NULL) {
        return;
    }
    cal->baseline_adc = 0U;
    cal->bottom_adc = 0U;
    cal->inv_span_q16 = 0UL;
    cal->cached_span = 0U;
    cal->cached_full_cmm = 0U;
    cal->press_decreases = press_decreases;
    cal->initialized = false;
}

void cfw_hall_cal_seed_baseline(cfw_hall_calibration_t *cal, uint16_t avg_raw_adc,
                                uint16_t assumed_span, uint16_t full_travel_cmm) {
    if (cal == NULL) {
        return;
    }
    cal->baseline_adc = avg_raw_adc;
    if (cal->press_decreases) {
        cal->bottom_adc =
            (avg_raw_adc > assumed_span) ? (uint16_t)(avg_raw_adc - assumed_span) : 0U;
    } else {
        uint32_t sum = (uint32_t)avg_raw_adc + (uint32_t)assumed_span;
        cal->bottom_adc = (sum > 4095UL) ? 4095U : (uint16_t)sum;
    }
    cal->initialized = true;
    cfw_hall_cal_refresh_cache(cal, full_travel_cmm);
}

void cfw_hall_cal_refresh_cache(cfw_hall_calibration_t *cal, uint16_t full_travel_cmm) {
    if (cal == NULL || full_travel_cmm == 0U) {
        return;
    }
    uint16_t span = calc_span(cal);
    if (span >= 64U) {
        /* 進位防截斷：((full_travel << 16) + span - 1) / span，避免 32-bit 溢位 */
        cal->inv_span_q16 = (((uint32_t)full_travel_cmm << 16) + (uint32_t)(span >> 1)) / span;
        cal->cached_span = span;
        cal->cached_full_cmm = full_travel_cmm;
    } else {
        cal->inv_span_q16 = 0UL;
        cal->cached_span = 0U;
        cal->cached_full_cmm = 0U;
    }
}

void cfw_hall_cal_track(cfw_hall_calibration_t *cal, uint16_t raw_adc, uint16_t assumed_span,
                        uint16_t noise_band) {
    if (cal == NULL) {
        return;
    }

    if (!cal->initialized) {
        cal->baseline_adc = raw_adc;
        if (cal->press_decreases) {
            cal->bottom_adc = (raw_adc > assumed_span) ? (uint16_t)(raw_adc - assumed_span) : 0U;
        } else {
            uint32_t sum = (uint32_t)raw_adc + (uint32_t)assumed_span;
            cal->bottom_adc = (sum > 4095UL) ? 4095U : (uint16_t)sum;
        }
        cal->initialized = true;
        cal->cached_span = 0U;
        return;
    }

    bool changed = false;
    if (cal->press_decreases) {
        /* 若讀值高於基準值，在雜訊帶內立即追隨，超出則緩慢跟隨溫漂 */
        if (raw_adc > cal->baseline_adc) {
            uint16_t diff = (uint16_t)(raw_adc - cal->baseline_adc);
            if (diff <= noise_band) {
                cal->baseline_adc = raw_adc;
            } else {
                cal->baseline_adc = (uint16_t)(cal->baseline_adc + 1U);
            }
            changed = true;
        }
        /* 若壓得比目前紀錄更深，自動擴展底端校準極值 */
        if (raw_adc < cal->bottom_adc) {
            cal->bottom_adc = raw_adc;
            changed = true;
        }
    } else {
        if (raw_adc < cal->baseline_adc) {
            uint16_t diff = (uint16_t)(cal->baseline_adc - raw_adc);
            if (diff <= noise_band) {
                cal->baseline_adc = raw_adc;
            } else {
                cal->baseline_adc = (uint16_t)(cal->baseline_adc - 1U);
            }
            changed = true;
        }
        if (raw_adc > cal->bottom_adc) {
            cal->bottom_adc = raw_adc;
            changed = true;
        }
    }

    if (changed) {
        cal->cached_span = 0U;
    }
}

uint16_t cfw_hall_filter_adc(cfw_hall_key_state_t *state, uint16_t raw_adc, uint8_t filter_shift,
                             uint16_t noise_band) {
    if (state == NULL) {
        return raw_adc;
    }
    if (!state->filter_primed || filter_shift == 0U) {
        state->filtered_adc = raw_adc;
        state->filter_primed = true;
        return raw_adc;
    }
    if (filter_shift > 3U) {
        filter_shift = 3U;
    }

    int32_t diff = (int32_t)raw_adc - (int32_t)state->filtered_adc;
    uint32_t abs_diff = (diff >= 0) ? (uint32_t)diff : (uint32_t)(-diff);

    /* 自適應快速直通：大位移按鍵動作直接跳過濾波器，維持零額外觸發延遲 */
    uint32_t bypass_thresh = (uint32_t)noise_band * 2U;
    if (bypass_thresh > 0U && abs_diff >= bypass_thresh) {
        state->filtered_adc = raw_adc;
        return raw_adc;
    }

    /* 小振幅雜訊以位元移位 EMA 平滑（無乘除法） */
    int32_t step = (diff >= 0) ? (diff >> filter_shift) : -((-diff) >> filter_shift);
    if (step == 0 && diff != 0) {
        step = (diff > 0) ? 1 : -1;
    }
    int32_t next = (int32_t)state->filtered_adc + step;
    if (next < 0) {
        next = 0;
    } else if (next > 4095) {
        next = 4095;
    }
    state->filtered_adc = (uint16_t)next;
    return state->filtered_adc;
}

uint16_t cfw_hall_adc_to_travel_cmm(uint16_t raw_adc, const cfw_hall_calibration_t *cal,
                                    uint16_t full_travel_cmm) {
    if (cal == NULL || full_travel_cmm == 0U) {
        return 0U;
    }

    uint32_t span = 0U;
    uint32_t delta = 0U;

    if (cal->press_decreases) {
        if (cal->baseline_adc <= cal->bottom_adc) {
            return 0U;
        }
        span = (uint32_t)(cal->baseline_adc - cal->bottom_adc);
        if (raw_adc >= cal->baseline_adc) {
            return 0U;
        }
        if (raw_adc <= cal->bottom_adc) {
            return full_travel_cmm;
        }
        delta = (uint32_t)(cal->baseline_adc - raw_adc);
    } else {
        if (cal->bottom_adc <= cal->baseline_adc) {
            return 0U;
        }
        span = (uint32_t)(cal->bottom_adc - cal->baseline_adc);
        if (raw_adc <= cal->baseline_adc) {
            return 0U;
        }
        if (raw_adc >= cal->bottom_adc) {
            return full_travel_cmm;
        }
        delta = (uint32_t)(raw_adc - cal->baseline_adc);
    }

    /* 快取命中：以單週期 32-bit 乘法取代耗時除法 */
    if (cal->inv_span_q16 != 0UL && cal->cached_span == span &&
        cal->cached_full_cmm == full_travel_cmm) {
        uint32_t travel = (delta * cal->inv_span_q16) >> 16;
        return (travel > (uint32_t)full_travel_cmm) ? full_travel_cmm : (uint16_t)travel;
    }

    uint32_t travel = (delta * (uint32_t)full_travel_cmm) / span;
    if (travel > (uint32_t)full_travel_cmm) {
        travel = (uint32_t)full_travel_cmm;
    }
    return (uint16_t)travel;
}

uint16_t cfw_hall_apply_deadzone(uint16_t travel_cmm, const cfw_hall_config_t *cfg) {
    if (cfg == NULL || cfg->full_travel_cmm == 0U) {
        return 0U;
    }
    uint32_t full = (uint32_t)cfg->full_travel_cmm;
    uint32_t top = (uint32_t)cfg->top_deadzone_cmm;
    uint32_t bottom = (uint32_t)cfg->bottom_deadzone_cmm;

    if (top == 0U && bottom == 0U) {
        return (travel_cmm > cfg->full_travel_cmm) ? cfg->full_travel_cmm : travel_cmm;
    }
    if (top + bottom >= full) {
        return (travel_cmm > cfg->full_travel_cmm) ? cfg->full_travel_cmm : travel_cmm;
    }
    if ((uint32_t)travel_cmm <= top) {
        return 0U;
    }
    uint32_t upper = full - bottom;
    if ((uint32_t)travel_cmm >= upper) {
        return cfg->full_travel_cmm;
    }

    uint32_t effective_span = upper - top;
    uint32_t scaled = (((uint32_t)travel_cmm - top) * full) / effective_span;
    return (scaled > full) ? cfg->full_travel_cmm : (uint16_t)scaled;
}

bool cfw_hall_update_with_curve(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                                const cfw_hall_config_t *cfg, const cfw_analog_curve_t *curve) {
    if (state == NULL || cfg == NULL) {
        return false;
    }

    uint16_t clamped = travel_cmm;
    if (clamped > cfg->full_travel_cmm) {
        clamped = cfg->full_travel_cmm;
    }
    state->travel_cmm = clamped;

    /* 同步透過類比曲線更新 0..255 正規化類比深度（供 Wooting Analog SDK / 手把） */
    state->analog_u8 = cfw_hall_eval_curve(curve, clamped, cfg->full_travel_cmm);

    /* 非 Rapid Trigger 模式：固定觸發點與遲滯釋放點 */
    if (!cfg->rapid_trigger_enable) {
        state->rt_active = false;
        if (!state->pressed) {
            if (clamped >= cfg->actuation_cmm) {
                state->pressed = true;
            }
        } else {
            uint16_t release_point =
                (cfg->release_cmm <= cfg->actuation_cmm) ? cfg->release_cmm : cfg->actuation_cmm;
            if (clamped <= release_point) {
                state->pressed = false;
            }
        }
        return state->pressed;
    }

    /* Rapid Trigger 模式：首次跨過觸發點即進入動態追蹤狀態 */
    if (!state->rt_active) {
        if (clamped >= cfg->actuation_cmm) {
            state->rt_active = true;
            state->pressed = true;
            state->extremum_cmm = clamped;
        }
        return state->pressed;
    }

    /* 檢查是否應離開 Rapid Trigger 區間 */
    if (cfg->continuous_rt) {
        if (clamped == 0U) {
            state->rt_active = false;
            state->pressed = false;
            state->extremum_cmm = 0U;
            return false;
        }
    } else if (clamped < cfg->actuation_cmm) {
        state->rt_active = false;
        state->pressed = false;
        state->extremum_cmm = clamped;
        return false;
    }

    /* 動態追蹤按壓極值與釋放極值（支援獨立上下行靈敏度，最低保底 0.01 mm 避免 0 值每幀震盪） */
    uint16_t rt_rel = (cfg->rt_release_cmm > 0U) ? cfg->rt_release_cmm : 1U;
    uint16_t rt_prs = (cfg->rt_press_cmm > 0U) ? cfg->rt_press_cmm : 1U;
    if (state->pressed) {
        if (clamped > state->extremum_cmm) {
            state->extremum_cmm = clamped;
        } else if ((uint16_t)(state->extremum_cmm - clamped) >= rt_rel) {
            state->pressed = false;
            state->extremum_cmm = clamped;
        }
    } else {
        if (clamped < state->extremum_cmm) {
            state->extremum_cmm = clamped;
        } else if ((uint16_t)(clamped - state->extremum_cmm) >= rt_prs) {
            state->pressed = true;
            state->extremum_cmm = clamped;
        }
    }

    return state->pressed;
}

bool cfw_hall_update(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                     const cfw_hall_config_t *cfg) {
    return cfw_hall_update_with_curve(state, travel_cmm, cfg, NULL);
}

/*
 * 物理磁偶極反平方霍爾線性化查表（d0=5.0 mm, L=4.0 mm，17 點步距 25 cmm）：
 * 補償霍爾磁軸前段磁通變化較平緩、後段陡降之物理非線性，使 0.1..4.0 mm 皆貼合真實鍵程。
 */
static const uint16_t k_hall_linearize_lut[17] = {
    0U,   57U,  105U, 145U, 179U, 210U, 237U, 260U, 282U,
    301U, 319U, 335U, 350U, 364U, 377U, 389U, 400U,
};

static uint16_t linearize_hall_travel(uint16_t raw_cmm, uint16_t full_travel_cmm) {
    if (raw_cmm == 0U || full_travel_cmm == 0U) {
        return 0U;
    }
    if (raw_cmm >= full_travel_cmm) {
        return full_travel_cmm;
    }
    /* 將任意滿行程歸一化至 0..400 cmm 查表並分段線性插值（400 mm 為常數快路徑） */
    uint32_t norm = (full_travel_cmm == 400U)
                        ? (uint32_t)raw_cmm
                        : (((uint32_t)raw_cmm * 400U) / (uint32_t)full_travel_cmm);
    uint32_t idx = norm / 25U;
    if (idx >= 16U) {
        return full_travel_cmm;
    }
    uint32_t rem = norm - idx * 25U;
    uint32_t y0 = k_hall_linearize_lut[idx];
    uint32_t y1 = k_hall_linearize_lut[idx + 1U];
    uint32_t lin = y0 + (((y1 - y0) * rem) / 25U);
    if (full_travel_cmm != 400U) {
        lin = (lin * (uint32_t)full_travel_cmm) / 400U;
    }
    return (lin > full_travel_cmm) ? full_travel_cmm : (uint16_t)lin;
}

bool cfw_hall_process_sample_ex(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                                uint16_t raw_adc, const cfw_hall_config_t *cfg,
                                const cfw_analog_curve_t *curve, uint16_t assumed_span,
                                uint16_t noise_band, uint8_t filter_shift) {
    if (state == NULL || cal == NULL || cfg == NULL) {
        return false;
    }
    uint16_t sample = cfw_hall_filter_adc(state, raw_adc, filter_shift, noise_band);
    cfw_hall_cal_track(cal, sample, assumed_span, noise_band);
    if (cal->cached_span == 0U || cal->cached_full_cmm != cfg->full_travel_cmm) {
        cfw_hall_cal_refresh_cache(cal, cfg->full_travel_cmm);
    }
    uint16_t raw_travel = cfw_hall_adc_to_travel_cmm(sample, cal, cfg->full_travel_cmm);
    uint16_t phys_travel = linearize_hall_travel(raw_travel, cfg->full_travel_cmm);
    uint16_t effective = cfw_hall_apply_deadzone(phys_travel, cfg);
    /* Linear 預設曲線直接走零除法快速路徑 */
    const cfw_analog_curve_t *eff_curve =
        (cfg->curve_id == (uint8_t)CFW_CURVE_LINEAR) ? NULL : curve;
    return cfw_hall_update_with_curve(state, effective, cfg, eff_curve);
}

bool cfw_hall_process_sample(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                             uint16_t raw_adc, const cfw_hall_config_t *cfg, uint16_t assumed_span,
                             uint16_t noise_band) {
    return cfw_hall_process_sample_ex(state, cal, raw_adc, cfg, NULL, assumed_span, noise_band, 0U);
}
