#include "cfw/hall.h"

#include "cfw/board_config.h"

#include <stddef.h>

/* 計算 0..400 cmm -> 0..255 之快速零除法常數：round(255 * 65536 / 400) = 41779 */
#define CFW_INV_400_TO_255_Q16 41780U
/* 零除法倒數常數：ceil(65536 / 25) = 2622（對 0..400 整數 100% 精確等於 x / 25） */
#define CFW_INV_25_Q16 2622U
/* 零除法倒數常數：round(65536 / 25) = 2621（供 0..25 餘數插值） */
#define CFW_INV_25_ROUND_Q16 2621U
/* 零除法倒數常數：ceil(1048576 / 400) = 2622（供非 400mm 軸體反縮放，零溢位） */
#define CFW_INV_400_Q20 2622U
/* 零除法倒數常數：round(64 * 65536 / 400) = 10486（供 65 點曲線 LUT 索引） */
#define CFW_INV_400_TO_64_Q16 10486U

/* 單鍵正向基線慢追死區（LSB）：取 noise_band/2（下限 4 LSB），
 * 高於靜止隨機雜訊半幅且大於共模溫補 ±2 LSB 門檻，
 * 徹底杜絕高頻正向雜訊與 250ms 共模下調形成棘輪效應（ratchet）把 bottom_adc 磨到 0 */
static inline uint16_t upward_track_deadband(uint16_t noise_band) {
    uint16_t half = (uint16_t)(noise_band >> 1);
    return (half >= 4U) ? half : 4U;
}

/* 3~8 kHz 連續串流掃描之正向基線安全網死區：高於完整峰對峰雜訊帶且須持續 200 幀 (~65ms)，
 * 讓一般共模溫漂全權交給 250ms 對稱追蹤，徹底杜絕 common_shift_lsb 與 above_base_cnt 互相拉扯 */
static inline uint16_t stream_upward_deadband(uint16_t noise_band) {
    return (noise_band >= 8U) ? noise_band : 8U;
}

static uint16_t clamp_u12_shift(uint16_t val, int16_t delta) {
    int32_t next = (int32_t)val + (int32_t)delta;
    if (next < 0) {
        return 0U;
    }
    if (next > 4095) {
        return 4095U;
    }
    return (uint16_t)next;
}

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

CFW_RAMFUNC uint8_t cfw_hall_eval_curve(const cfw_analog_curve_t *curve, uint16_t travel_cmm,
                                        uint16_t full_travel_cmm) {
    if (full_travel_cmm == 0U || travel_cmm == 0U) {
        return 0U;
    }
    if (curve == NULL) {
        if (travel_cmm >= full_travel_cmm) {
            return 255U;
        }
        if (full_travel_cmm == 400U) {
            uint32_t fast = ((uint32_t)travel_cmm * CFW_INV_400_TO_255_Q16) >> 16;
            return (fast > 255U) ? 255U : (uint8_t)fast;
        }
        uint32_t lin = ((uint32_t)travel_cmm * 255U) / (uint32_t)full_travel_cmm;
        return (lin > 255U) ? 255U : (uint8_t)lin;
    }

    const cfw_analog_curve_point_t *pts = curve->points;
    /* 將任意軸體行程歸一化至 0..400 cmm 標準曲線座標空間，避免短行程軸體尾端斷崖失真；
     * 滿行程亦尊重自訂曲線尾點（不硬塞 255），支援限幅自訂曲線 */
    uint16_t eval_x = 400U;
    if (travel_cmm < full_travel_cmm) {
        eval_x = travel_cmm;
        if (full_travel_cmm != 400U) {
            uint32_t scaled =
                ((uint32_t)travel_cmm * 400U + (uint32_t)(full_travel_cmm >> 1)) /
                (uint32_t)full_travel_cmm;
            eval_x = (scaled > 400U) ? 400U : (uint16_t)scaled;
        }
    }
    if (eval_x <= pts[0].x_cmm) {
        return pts[0].y_u8;
    }
    for (uint32_t i = 0U; i < (CFW_ANALOG_CURVE_POINTS - 1U); ++i) {
        uint16_t x0 = pts[i].x_cmm;
        uint16_t x1 = pts[i + 1U].x_cmm;
        if (eval_x <= x1) {
            if (x1 <= x0) {
                return pts[i + 1U].y_u8;
            }
            int32_t dy = (int32_t)pts[i + 1U].y_u8 - (int32_t)pts[i].y_u8;
            int32_t dx = (int32_t)(x1 - x0);
            int32_t num = (int32_t)(eval_x - x0) * dy;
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

void cfw_hall_curve_bake_lut(const cfw_analog_curve_t *curve, uint16_t full_travel_cmm,
                             cfw_analog_curve_lut_t *out_lut) {
    (void)full_travel_cmm;
    if (out_lut == NULL) {
        return;
    }
    /* 統一以標準 0..400 cmm 空間烘焙 LUT，讓混軸鍵盤（320/350/380/400 等）共用同一組零除法 LUT */
    const uint16_t eff_full = 400U;
    for (uint32_t i = 0U; i < CFW_ANALOG_CURVE_LUT_SIZE; ++i) {
        if (i == 0U) {
            /* LUT[0] 儲存曲線於 x -> 0+ 之右極限值，使第 0 格 (0 < travel < 6 cmm) 插值
             * 與 cfw_hall_eval_curve() 完全一致；travel==0 由呼叫端獨立回傳 0U */
            if (curve == NULL) {
                out_lut->y[0] = 0U;
            } else {
                uint8_t y0_plus = curve->points[0].y_u8;
                if (curve->points[0].x_cmm == 0U) {
                    for (uint32_t p = 1U; p < CFW_ANALOG_CURVE_POINTS; ++p) {
                        if (curve->points[p].x_cmm == 0U) {
                            y0_plus = curve->points[p].y_u8;
                        } else {
                            break;
                        }
                    }
                }
                out_lut->y[0] = y0_plus;
            }
            continue;
        }
        uint16_t x = (uint16_t)((i * (uint32_t)eff_full + 32UL) >> 6);
        if (x > eff_full) {
            x = eff_full;
        }
        out_lut->y[i] = cfw_hall_eval_curve(curve, x, eff_full);
    }
    out_lut->baked_full_cmm = eff_full;
    out_lut->valid = true;
}

CFW_RAMFUNC uint8_t cfw_hall_eval_curve_lut(const cfw_analog_curve_lut_t *lut, uint16_t travel_cmm,
                                            uint16_t full_travel_cmm, uint32_t inv_full_400_q16) {
    if (lut == NULL || !lut->valid || full_travel_cmm == 0U || travel_cmm == 0U) {
        return 0U;
    }
    if (travel_cmm >= full_travel_cmm) {
        return lut->y[CFW_ANALOG_CURVE_LUT_SIZE - 1U];
    }
    /* 將 travel_cmm 歸一化至 0..400 再映射到 Q8 (0..64*256 = 16384)，全程 0 次除法 */
    uint32_t norm400 = (uint32_t)travel_cmm;
    if (full_travel_cmm != 400U) {
        if (inv_full_400_q16 != 0U) {
            norm400 = ((uint32_t)travel_cmm * inv_full_400_q16 + 32768U) >> 16;
        } else {
            norm400 = ((uint32_t)travel_cmm * 400U) / (uint32_t)full_travel_cmm;
        }
        if (norm400 > 400U) {
            norm400 = 400U;
        }
    }
    /* pos_q8 = norm400 * (64 * 256 / 400) = norm400 * 40.96 ≈ (norm400 * 10486) >> 8 */
    uint32_t pos_q8 = (norm400 * CFW_INV_400_TO_64_Q16) >> 8;
    uint32_t idx = pos_q8 >> 8;
    if (idx >= (CFW_ANALOG_CURVE_LUT_SIZE - 1U)) {
        return lut->y[CFW_ANALOG_CURVE_LUT_SIZE - 1U];
    }
    uint32_t frac = pos_q8 & 0xFFU;
    int32_t y0 = (int32_t)lut->y[idx];
    int32_t y1 = (int32_t)lut->y[idx + 1U];
    int32_t val = y0 + (((y1 - y0) * (int32_t)frac + 128) >> 8);
    if (val < 0) {
        return 0U;
    }
    if (val > 255) {
        return 255U;
    }
    return (uint8_t)val;
}

void cfw_hall_state_init(cfw_hall_key_state_t *state) {
    if (state == NULL) {
        return;
    }
    state->filtered_adc = 0U;
    state->raw_prev1 = 0U;
    state->raw_prev2 = 0U;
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
    cal->inv_full_400_q16 = 0UL;
    cal->inv_eff_span_q16 = 0UL;
    cal->cached_span = 0U;
    cal->cached_full_cmm = 0U;
    cal->cached_top_dz = 0xFFFFU;
    cal->cached_bottom_dz = 0xFFFFU;
    cal->rest_zero_delta = 0U;
    cal->nominal_span = 0U;
    cal->steady_ref_adc = 0U;
    cal->above_base_cnt = 0U;
    cal->steady_below_cnt = 0U;
    cal->press_decreases = press_decreases;
    cal->initialized = false;
}

void cfw_hall_cal_seed_baseline(cfw_hall_calibration_t *cal, uint16_t avg_raw_adc,
                                uint16_t assumed_span, uint16_t full_travel_cmm) {
    if (cal == NULL) {
        return;
    }
    cal->baseline_adc = avg_raw_adc;
    cal->steady_ref_adc = avg_raw_adc;
    cal->above_base_cnt = 0U;
    cal->steady_below_cnt = 0U;
    if (cal->press_decreases) {
        cal->bottom_adc =
            (avg_raw_adc > assumed_span) ? (uint16_t)(avg_raw_adc - assumed_span) : 0U;
    } else {
        uint32_t sum = (uint32_t)avg_raw_adc + (uint32_t)assumed_span;
        cal->bottom_adc = (sum > 4095UL) ? 4095U : (uint16_t)sum;
    }
    cal->nominal_span = calc_span(cal);
    cal->initialized = true;
    cfw_hall_cal_refresh_cache(cal, full_travel_cmm);
}

void cfw_hall_cal_refresh_cache(cfw_hall_calibration_t *cal, uint16_t full_travel_cmm) {
    if (cal == NULL || full_travel_cmm == 0U) {
        return;
    }
    cal->inv_full_400_q16 =
        (full_travel_cmm == 400U)
            ? (1U << 16)
            : (((400U << 16) + (uint32_t)(full_travel_cmm >> 1)) / (uint32_t)full_travel_cmm);
    uint16_t span = calc_span(cal);
    if (span >= 64U) {
        /* 進位防截斷：((full_travel << 16) + span / 2) / span，避免 32-bit 溢位 */
        cal->inv_span_q16 = (((uint32_t)full_travel_cmm << 16) + (uint32_t)(span >> 1)) / span;
        cal->cached_span = span;
        cal->cached_full_cmm = full_travel_cmm;
    } else {
        cal->inv_span_q16 = 0UL;
        cal->cached_span = 0U;
        cal->cached_full_cmm = 0U;
    }
    /* 滿行程變動時使死區倒數快取與靜止零行程門檻失效，於下次處理自動重建 */
    cal->inv_eff_span_q16 = 0UL;
    cal->cached_top_dz = 0xFFFFU;
    cal->cached_bottom_dz = 0xFFFFU;
    cal->rest_zero_delta = 0U;
}

CFW_RAMFUNC void cfw_hall_cal_track(cfw_hall_calibration_t *cal, uint16_t raw_adc,
                                    uint16_t assumed_span, uint16_t noise_band) {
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
        cal->nominal_span = calc_span(cal);
        cal->steady_ref_adc = raw_adc;
        cal->above_base_cnt = 0U;
        cal->steady_below_cnt = 0U;
        cal->initialized = true;
        cal->cached_span = 0U;
        return;
    }

    bool changed = false;
    uint16_t up_db = upward_track_deadband(noise_band);
    if (cal->press_decreases) {
        /* 連續 16 幀高於靜止基準 + up_db 才雙邊同步上移 +1，維持跨度不變並杜絕雜訊棘輪 */
        if (raw_adc >= (uint16_t)(cal->baseline_adc + up_db)) {
            if (++cal->above_base_cnt >= 16U) {
                cal->above_base_cnt = 0U;
                if (cal->baseline_adc < 4095U) {
                    cal->baseline_adc = (uint16_t)(cal->baseline_adc + 1U);
                    cal->bottom_adc = clamp_u12_shift(cal->bottom_adc, 1);
                    changed = true;
                }
            }
        } else {
            cal->above_base_cnt = 0U;
        }
        /* 若壓得比目前紀錄更深，自動擴展底端校準極值 */
        if (raw_adc < cal->bottom_adc) {
            cal->bottom_adc = raw_adc;
            changed = true;
        }
    } else {
        if ((uint32_t)raw_adc + (uint32_t)up_db <= (uint32_t)cal->baseline_adc) {
            if (++cal->above_base_cnt >= 16U) {
                cal->above_base_cnt = 0U;
                if (cal->baseline_adc > 0U) {
                    cal->baseline_adc = (uint16_t)(cal->baseline_adc - 1U);
                    cal->bottom_adc = clamp_u12_shift(cal->bottom_adc, -1);
                    changed = true;
                }
            }
        } else {
            cal->above_base_cnt = 0U;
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

CFW_RAMFUNC uint16_t cfw_hall_filter_adc(cfw_hall_key_state_t *state, uint16_t raw_adc,
                                         uint8_t filter_shift, uint16_t noise_band) {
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

CFW_RAMFUNC uint16_t cfw_hall_adc_to_travel_cmm(uint16_t raw_adc, const cfw_hall_calibration_t *cal,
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

static CFW_RAMFUNC uint16_t apply_deadzone_fast(uint16_t travel_cmm, const cfw_hall_config_t *cfg,
                                                cfw_hall_calibration_t *cal) {
    uint32_t full = (uint32_t)cfg->full_travel_cmm;
    uint32_t top = (uint32_t)cfg->top_deadzone_cmm;
    uint32_t bottom = (uint32_t)cfg->bottom_deadzone_cmm;

    if (full == 0U) {
        return 0U;
    }
    if ((top == 0U && bottom == 0U) || (top + bottom >= full)) {
        return (travel_cmm > cfg->full_travel_cmm) ? cfg->full_travel_cmm : travel_cmm;
    }
    if ((uint32_t)travel_cmm <= top) {
        return 0U;
    }
    uint32_t upper = full - bottom;
    if ((uint32_t)travel_cmm >= upper) {
        return cfg->full_travel_cmm;
    }
    if (cal->inv_eff_span_q16 == 0UL || cal->cached_top_dz != cfg->top_deadzone_cmm ||
        cal->cached_bottom_dz != cfg->bottom_deadzone_cmm ||
        cal->cached_full_cmm != cfg->full_travel_cmm) {
        uint32_t effective_span = upper - top;
        cal->inv_eff_span_q16 = ((full << 16) + (effective_span >> 1)) / effective_span;
        cal->cached_top_dz = cfg->top_deadzone_cmm;
        cal->cached_bottom_dz = cfg->bottom_deadzone_cmm;
    }
    uint32_t scaled = (((uint32_t)travel_cmm - top) * cal->inv_eff_span_q16) >> 16;
    return (scaled > full) ? cfg->full_travel_cmm : (uint16_t)scaled;
}

static CFW_RAMFUNC bool update_hall_state_core(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                                               const cfw_hall_config_t *cfg, uint8_t analog_u8) {
    uint16_t clamped = travel_cmm;
    if (clamped > cfg->full_travel_cmm) {
        clamped = cfg->full_travel_cmm;
    }
    state->travel_cmm = clamped;
    state->analog_u8 = analog_u8;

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

bool cfw_hall_update_with_curve(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                                const cfw_hall_config_t *cfg, const cfw_analog_curve_t *curve) {
    if (state == NULL || cfg == NULL) {
        return false;
    }
    uint16_t clamped = (travel_cmm > cfg->full_travel_cmm) ? cfg->full_travel_cmm : travel_cmm;
    uint8_t analog_u8 = cfw_hall_eval_curve(curve, clamped, cfg->full_travel_cmm);
    return update_hall_state_core(state, clamped, cfg, analog_u8);
}

bool cfw_hall_update(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                     const cfw_hall_config_t *cfg) {
    return cfw_hall_update_with_curve(state, travel_cmm, cfg, NULL);
}

/*
 * 物理磁偶極反平方霍爾線性化查表（d0=5.0 mm, L=4.0 mm，17 點步距 25 cmm）：
 * 置於 .rodata 透過 Flash D-Code 獨立匯流排讀取，並以 Q16 倒數乘法完全消滅除法。
 */
static const uint16_t k_hall_linearize_lut[17] = {
    0U,   57U,  105U, 145U, 179U, 210U, 237U, 260U, 282U,
    301U, 319U, 335U, 350U, 364U, 377U, 389U, 400U,
};

static CFW_RAMFUNC uint16_t linearize_hall_travel_fast(uint16_t raw_cmm, uint16_t full_travel_cmm,
                                                       uint32_t inv_full_400_q16) {
    if (raw_cmm == 0U || full_travel_cmm == 0U) {
        return 0U;
    }
    if (raw_cmm >= full_travel_cmm) {
        return full_travel_cmm;
    }
    /* 將任意滿行程歸一化至 0..400 cmm（全程 0 次 32-bit 除法） */
    uint32_t norm = (uint32_t)raw_cmm;
    if (full_travel_cmm != 400U) {
        if (inv_full_400_q16 != 0U) {
            norm = ((uint32_t)raw_cmm * inv_full_400_q16 + 32768U) >> 16;
        } else {
            norm = ((uint32_t)raw_cmm * 400U) / (uint32_t)full_travel_cmm;
        }
        if (norm > 400U) {
            norm = 400U;
        }
    }
    uint32_t idx = (norm * CFW_INV_25_Q16) >> 16;
    if (idx >= 16U) {
        return full_travel_cmm;
    }
    uint32_t rem = norm - idx * 25U;
    uint32_t y0 = k_hall_linearize_lut[idx];
    uint32_t y1 = k_hall_linearize_lut[idx + 1U];
    uint32_t lin = y0 + ((((y1 - y0) * rem) * CFW_INV_25_ROUND_Q16 + 32768U) >> 16);
    if (full_travel_cmm != 400U) {
        lin = ((lin * (uint32_t)full_travel_cmm) * CFW_INV_400_Q20 + 524288U) >> 20;
    }
    return (lin > full_travel_cmm) ? full_travel_cmm : (uint16_t)lin;
}

CFW_RAMFUNC bool cfw_hall_process_sample_fast(cfw_hall_key_state_t *state,
                                              cfw_hall_calibration_t *cal, uint16_t raw_adc,
                                              const cfw_hall_config_t *cfg,
                                              const cfw_analog_curve_t *curve,
                                              const cfw_analog_curve_lut_t *curve_lut,
                                              uint16_t assumed_span, uint16_t noise_band,
                                              uint8_t filter_shift) {
    if (state == NULL || cal == NULL || cfg == NULL) {
        return false;
    }
    uint16_t sample = cfw_hall_filter_adc(state, raw_adc, filter_shift, noise_band);
    cfw_hall_cal_track(cal, sample, assumed_span, noise_band);
    if (cal->cached_span == 0U || cal->cached_full_cmm != cfg->full_travel_cmm) {
        cfw_hall_cal_refresh_cache(cal, cfg->full_travel_cmm);
    }
    if (cal->cached_top_dz != cfg->top_deadzone_cmm ||
        cal->cached_bottom_dz != cfg->bottom_deadzone_cmm) {
        /* 計算精準靜止零行程門檻（反平方前段斜率 57/25 = 2.28x，減 1 LSB 安全餘量確保 0 誤差） */
        uint16_t full = cfg->full_travel_cmm;
        uint16_t top = cfg->top_deadzone_cmm;
        uint16_t bottom = cfg->bottom_deadzone_cmm;
        if (full > 0U && (uint32_t)top + (uint32_t)bottom < (uint32_t)full) {
            uint32_t eff = (uint32_t)full - (uint32_t)top - (uint32_t)bottom;
            cal->inv_eff_span_q16 = (((uint32_t)full << 16) + (eff >> 1)) / eff;
            if (top > 0U && cal->cached_span >= 64U) {
                /* 估算起點後直接以實際慢路徑線性化驗證，數學保證 rest_zero_delta 內 0 誤差 */
                uint32_t safe_delta =
                    ((uint32_t)top * 25U * (uint32_t)cal->cached_span) / (57U * (uint32_t)full);
                if (safe_delta > cal->cached_span) {
                    safe_delta = cal->cached_span;
                }
                while (safe_delta > 0U) {
                    uint16_t test_adc = cal->press_decreases
                                            ? (uint16_t)(cal->baseline_adc - (uint16_t)safe_delta)
                                            : (uint16_t)(cal->baseline_adc + (uint16_t)safe_delta);
                    uint16_t rt = cfw_hall_adc_to_travel_cmm(test_adc, cal, full);
                    uint16_t pt = linearize_hall_travel_fast(rt, full, cal->inv_full_400_q16);
                    if (pt <= top) {
                        break;
                    }
                    safe_delta--;
                }
                cal->rest_zero_delta = (uint16_t)safe_delta;
            } else {
                cal->rest_zero_delta = 0U;
            }
        } else {
            cal->inv_eff_span_q16 = 0UL;
            cal->rest_zero_delta = 0U;
        }
        cal->cached_top_dz = top;
        cal->cached_bottom_dz = bottom;
    }

    /* 零誤差靜止極速直通：未按下且位於頂部死區安全下界內，免除線性化、死區與曲線全部運算 */
    if (!state->pressed && !state->rt_active && cal->initialized) {
        if (cal->press_decreases) {
            if (sample >= cal->baseline_adc ||
                (uint16_t)(cal->baseline_adc - sample) <= cal->rest_zero_delta) {
                state->travel_cmm = 0U;
                state->analog_u8 = 0U;
                return false;
            }
        } else {
            if (sample <= cal->baseline_adc ||
                (uint16_t)(sample - cal->baseline_adc) <= cal->rest_zero_delta) {
                state->travel_cmm = 0U;
                state->analog_u8 = 0U;
                return false;
            }
        }
    }

    uint16_t raw_travel = cfw_hall_adc_to_travel_cmm(sample, cal, cfg->full_travel_cmm);
    uint16_t phys_travel =
        linearize_hall_travel_fast(raw_travel, cfg->full_travel_cmm, cal->inv_full_400_q16);
    uint16_t effective = apply_deadzone_fast(phys_travel, cfg, cal);

    uint8_t analog_u8 = 0U;
    if (effective == 0U) {
        analog_u8 = 0U;
    } else if (curve == NULL) {
        if (effective >= cfg->full_travel_cmm) {
            analog_u8 = 255U;
        } else {
            uint32_t norm400 = (uint32_t)effective;
            if (cfg->full_travel_cmm != 400U && cal->inv_full_400_q16 != 0U) {
                norm400 = ((uint32_t)effective * cal->inv_full_400_q16 + 32768U) >> 16;
                if (norm400 > 400U) {
                    norm400 = 400U;
                }
            }
            uint32_t fast = (norm400 * CFW_INV_400_TO_255_Q16) >> 16;
            analog_u8 = (fast > 255U) ? 255U : (uint8_t)fast;
        }
    } else if (curve_lut != NULL && curve_lut->valid) {
        analog_u8 = cfw_hall_eval_curve_lut(curve_lut, effective, cfg->full_travel_cmm,
                                            cal->inv_full_400_q16);
    } else {
        analog_u8 = cfw_hall_eval_curve(curve, effective, cfg->full_travel_cmm);
    }
    return update_hall_state_core(state, effective, cfg, analog_u8);
}

CFW_RAMFUNC bool cfw_hall_process_sample_ex(cfw_hall_key_state_t *state,
                                            cfw_hall_calibration_t *cal, uint16_t raw_adc,
                                            const cfw_hall_config_t *cfg,
                                            const cfw_analog_curve_t *curve, uint16_t assumed_span,
                                            uint16_t noise_band, uint8_t filter_shift) {
    return cfw_hall_process_sample_fast(state, cal, raw_adc, cfg, curve, NULL, assumed_span,
                                        noise_band, filter_shift);
}

CFW_RAMFUNC void cfw_hall_process_column_batch(cfw_hall_col_batch_t *batch) {
    if (batch == NULL) {
        return;
    }
    uint8_t row_mask = batch->row_mask;
    uint8_t key_count = batch->key_count;
    uint8_t filter_shift = batch->filter_shift;
    uint16_t assumed_span = batch->assumed_span;
    uint16_t noise_band = batch->noise_band;
    bool any_pressed = batch->any_pressed;
    bool pressed_changed = batch->pressed_changed;
    bool travel_changed = batch->travel_changed;

    for (uint8_t row = 0U; row < CFW_MATRIX_ROWS; ++row) {
        if (((row_mask >> row) & 1U) == 0U) {
            continue;
        }
        uint8_t k = batch->site_to_key_base[row];
        if (k >= key_count) {
            continue;
        }
        cfw_hall_key_state_t *st = &batch->states[k];
        cfw_hall_calibration_t *cal = &batch->cals[k];
        const cfw_hall_config_t *hcfg = &batch->cfgs[k];
        uint16_t raw = batch->raw_adc_base[row];

        /* 超精簡靜止快路徑：濾波直通／小振幅濾波 + 確認在靜止安全帶內直接跳過全部重運算 */
        if (!st->pressed && !st->rt_active && cal->initialized && cal->press_decreases &&
            cal->cached_span != 0U && cal->cached_full_cmm == hcfg->full_travel_cmm &&
            cal->cached_top_dz == hcfg->top_deadzone_cmm &&
            cal->cached_bottom_dz == hcfg->bottom_deadzone_cmm) {
            uint16_t sample = raw;
            if (filter_shift != 0U && st->filter_primed) {
                sample = cfw_hall_filter_adc(st, raw, filter_shift, noise_band);
            } else {
                st->filtered_adc = raw;
                st->filter_primed = true;
            }
            if (sample > cal->baseline_adc) {
                if (sample >= (uint16_t)(cal->baseline_adc + stream_upward_deadband(noise_band))) {
                    if (++cal->above_base_cnt >= 200U) {
                        cal->above_base_cnt = 0U;
                        if (cal->baseline_adc < 4095U) {
                            cal->baseline_adc = (uint16_t)(cal->baseline_adc + 1U);
                            cal->bottom_adc = clamp_u12_shift(cal->bottom_adc, 1);
                            cal->cached_span = 0U;
                        }
                    }
                } else {
                    cal->above_base_cnt = 0U;
                }
                if (st->travel_cmm != 0U) {
                    st->travel_cmm = 0U;
                    st->analog_u8 = 0U;
                    batch->travel_arr[k] = 0U;
                    batch->analog_arr[k] = 0U;
                    travel_changed = true;
                }
                continue;
            }
            cal->above_base_cnt = 0U;
            if ((uint16_t)(cal->baseline_adc - sample) <= cal->rest_zero_delta) {
                if (st->travel_cmm != 0U) {
                    st->travel_cmm = 0U;
                    st->analog_u8 = 0U;
                    batch->travel_arr[k] = 0U;
                    batch->analog_arr[k] = 0U;
                    travel_changed = true;
                }
                continue;
            }
            /* 已離開靜止帶：用已濾波樣本走完整計算（filter_shift=0 避免重複濾波） */
            const cfw_analog_curve_t *curve =
                (batch->curves != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
                    ? &batch->curves[hcfg->curve_id]
                    : NULL;
            const cfw_analog_curve_lut_t *lut =
                (batch->curve_luts != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
                    ? &batch->curve_luts[hcfg->curve_id]
                    : NULL;
            bool new_pressed = cfw_hall_process_sample_fast(st, cal, sample, hcfg, curve, lut,
                                                            assumed_span, noise_band, 0U);
            if (new_pressed != batch->pressed_arr[k]) {
                batch->pressed_arr[k] = new_pressed;
                pressed_changed = true;
            }
            if (new_pressed) {
                any_pressed = true;
            }
            uint16_t new_travel = st->travel_cmm;
            if (new_travel != batch->travel_arr[k]) {
                batch->travel_arr[k] = new_travel;
                travel_changed = true;
            }
            batch->analog_arr[k] = st->analog_u8;
            continue;
        }

        const cfw_analog_curve_t *curve =
            (batch->curves != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
                ? &batch->curves[hcfg->curve_id]
                : NULL;
        const cfw_analog_curve_lut_t *lut =
            (batch->curve_luts != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
                ? &batch->curve_luts[hcfg->curve_id]
                : NULL;
        bool new_pressed = cfw_hall_process_sample_fast(st, cal, raw, hcfg, curve, lut,
                                                        assumed_span, noise_band, filter_shift);
        if (new_pressed != batch->pressed_arr[k]) {
            batch->pressed_arr[k] = new_pressed;
            pressed_changed = true;
        }
        if (new_pressed) {
            any_pressed = true;
        }
        uint16_t new_travel = st->travel_cmm;
        if (new_travel != batch->travel_arr[k]) {
            batch->travel_arr[k] = new_travel;
            travel_changed = true;
        }
        batch->analog_arr[k] = st->analog_u8;
    }

    batch->any_pressed = any_pressed;
    batch->pressed_changed = pressed_changed;
    batch->travel_changed = travel_changed;
}

#if CFW_MATRIX_KEY_COUNT > 64U
static inline uint16_t cfw_median3_u16(uint16_t a, uint16_t b, uint16_t c) {
    uint16_t hi = (a > b) ? a : b;
    uint16_t lo = (a < b) ? a : b;
    if (c > hi) {
        return hi;
    }
    if (c < lo) {
        return lo;
    }
    return c;
}
#endif

CFW_RAMFUNC void cfw_hall_process_key_stream(cfw_hall_stream_ctx_t *sctx, uint8_t key_idx,
                                             uint16_t raw_adc) {
    if (sctx == NULL || key_idx >= sctx->key_count) {
        return;
    }
    cfw_hall_key_state_t *st = &sctx->states[key_idx];
    cfw_hall_calibration_t *cal = &sctx->cals[key_idx];
    const cfw_hall_config_t *hcfg = &sctx->cfgs[key_idx];
    uint8_t filter_shift = sctx->filter_shift;

#if CFW_MATRIX_KEY_COUNT > 64U
    /* 3-sample median despiker: eliminates 100% of single-frame USB/EMI ADC impulses
     * with only 1 scan frame (~0.35 ms) max latency and zero ramp distortion. */
    if (!st->filter_primed) {
        st->raw_prev1 = raw_adc;
        st->raw_prev2 = raw_adc;
    } else {
        uint16_t despiked = cfw_median3_u16(st->raw_prev2, st->raw_prev1, raw_adc);
        st->raw_prev2 = st->raw_prev1;
        st->raw_prev1 = raw_adc;
        raw_adc = despiked;
    }
#endif

    /* 超精簡靜止直通（僅 ~20 條指令，完美藏進單鍵 0.74 µs / 160 cycles ADC 硬體轉換空檔） */
    if (!st->pressed && !st->rt_active && cal->initialized && cal->press_decreases &&
        cal->cached_span != 0U && cal->cached_full_cmm == hcfg->full_travel_cmm &&
        cal->cached_top_dz == hcfg->top_deadzone_cmm &&
        cal->cached_bottom_dz == hcfg->bottom_deadzone_cmm) {
        uint16_t sample = raw_adc;
        if (filter_shift != 0U && st->filter_primed) {
            sample = cfw_hall_filter_adc(st, raw_adc, filter_shift, sctx->noise_band);
        } else {
            st->filtered_adc = raw_adc;
            st->filter_primed = true;
        }
        if (sample > cal->baseline_adc) {
            if (sample >= (uint16_t)(cal->baseline_adc + stream_upward_deadband(sctx->noise_band))) {
                if (++cal->above_base_cnt >= 200U) {
                    cal->above_base_cnt = 0U;
                    if (cal->baseline_adc < 4095U) {
                        cal->baseline_adc = (uint16_t)(cal->baseline_adc + 1U);
                        cal->bottom_adc = clamp_u12_shift(cal->bottom_adc, 1);
                        cal->cached_span = 0U;
                    }
                }
            } else {
                cal->above_base_cnt = 0U;
            }
            if (st->travel_cmm != 0U) {
                st->travel_cmm = 0U;
                st->analog_u8 = 0U;
                sctx->travel_arr[key_idx] = 0U;
                sctx->analog_arr[key_idx] = 0U;
                sctx->travel_changed = true;
            }
            return;
        }
        cal->above_base_cnt = 0U;
        if ((uint16_t)(cal->baseline_adc - sample) <= cal->rest_zero_delta) {
            if (st->travel_cmm != 0U) {
                st->travel_cmm = 0U;
                st->analog_u8 = 0U;
                sctx->travel_arr[key_idx] = 0U;
                sctx->analog_arr[key_idx] = 0U;
                sctx->travel_changed = true;
            }
            return;
        }
        const cfw_analog_curve_t *curve =
            (sctx->curves != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
                ? &sctx->curves[hcfg->curve_id]
                : NULL;
        const cfw_analog_curve_lut_t *lut =
            (sctx->curve_luts != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
                ? &sctx->curve_luts[hcfg->curve_id]
                : NULL;
        bool new_pressed = cfw_hall_process_sample_fast(st, cal, sample, hcfg, curve, lut,
                                                        sctx->assumed_span, sctx->noise_band, 0U);
        if (new_pressed != sctx->pressed_arr[key_idx]) {
            sctx->pressed_arr[key_idx] = new_pressed;
            sctx->pressed_changed = true;
        }
        if (new_pressed) {
            sctx->any_pressed = true;
        }
        uint16_t new_travel = st->travel_cmm;
        if (new_travel != sctx->travel_arr[key_idx]) {
            sctx->travel_arr[key_idx] = new_travel;
            sctx->travel_changed = true;
        }
        sctx->analog_arr[key_idx] = st->analog_u8;
        return;
    }

    const cfw_analog_curve_t *curve =
        (sctx->curves != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
            ? &sctx->curves[hcfg->curve_id]
            : NULL;
    const cfw_analog_curve_lut_t *lut =
        (sctx->curve_luts != NULL && hcfg->curve_id < CFW_MAX_ANALOG_CURVES)
            ? &sctx->curve_luts[hcfg->curve_id]
            : NULL;
    bool new_pressed = cfw_hall_process_sample_fast(
        st, cal, raw_adc, hcfg, curve, lut, sctx->assumed_span, sctx->noise_band, filter_shift);
    if (new_pressed != sctx->pressed_arr[key_idx]) {
        sctx->pressed_arr[key_idx] = new_pressed;
        sctx->pressed_changed = true;
    }
    if (new_pressed) {
        sctx->any_pressed = true;
    }
    uint16_t new_travel = st->travel_cmm;
    if (new_travel != sctx->travel_arr[key_idx]) {
        sctx->travel_arr[key_idx] = new_travel;
        sctx->travel_changed = true;
    }
    sctx->analog_arr[key_idx] = st->analog_u8;
}

void cfw_hall_thermal_init(cfw_hall_thermal_ctx_t *tctx) {
    if (tctx == NULL) {
        return;
    }
    tctx->ref_temp_c_x10 = 250;
    tctx->cur_temp_c_x10 = 250;
    tctx->ref_vdda_mv = 3300U;
    tctx->cur_vdda_mv = 3300U;
    tctx->common_shift_lsb = 0;
    tctx->span_scale_permille = 1000U;
    tctx->update_count = 0UL;
    tctx->sensors_primed = false;
}

int16_t cfw_hall_thermal_guard_rail(cfw_hall_thermal_ctx_t *tctx, cfw_hall_calibration_t *cals,
                                    const cfw_hall_key_state_t *states, uint8_t key_count) {
    if (tctx == NULL || cals == NULL || states == NULL || key_count < 32U ||
        key_count > CFW_MATRIX_KEY_COUNT) {
        return 0;
    }

    int16_t all_diffs[CFW_MATRIX_KEY_COUNT];
    uint8_t all_cnt = 0U;
    for (uint8_t k = 0U; k < key_count; ++k) {
        if (!cals[k].initialized || !states[k].filter_primed) {
            continue;
        }
        int32_t d32 = (int32_t)states[k].filtered_adc - (int32_t)cals[k].baseline_adc;
        if (d32 > 32767) {
            d32 = 32767;
        } else if (d32 < -32768) {
            d32 = -32768;
        }
        all_diffs[all_cnt++] = (int16_t)d32;
    }
    if (all_cnt < 32U) {
        return 0;
    }
    for (uint8_t i = 1U; i < all_cnt; ++i) {
        int16_t key = all_diffs[i];
        int16_t j = (int16_t)i - 1;
        while (j >= 0 && all_diffs[j] > key) {
            all_diffs[j + 1] = all_diffs[j];
            j--;
        }
        all_diffs[j + 1] = key;
    }
    int16_t q25 = all_diffs[all_cnt >> 2];
    int16_t med = all_diffs[all_cnt >> 1];
    int16_t q75 = all_diffs[(all_cnt * 3U) >> 2];
    int32_t iqr = (int32_t)q75 - (int32_t)q25;
    if (iqr <= 32 && ((med <= -20 && med >= -250) || (med >= 20 && med <= 250))) {
        for (uint8_t k = 0U; k < key_count; ++k) {
            if (!cals[k].initialized) {
                continue;
            }
            cals[k].baseline_adc = clamp_u12_shift(cals[k].baseline_adc, med);
            cals[k].bottom_adc = clamp_u12_shift(cals[k].bottom_adc, med);
            cals[k].cached_span = 0U;
        }
        tctx->common_shift_lsb = (int16_t)(tctx->common_shift_lsb + med);
        tctx->update_count++;
        return med;
    }
    return 0;
}

int16_t cfw_hall_thermal_track_common(cfw_hall_thermal_ctx_t *tctx, cfw_hall_calibration_t *cals,
                                      const cfw_hall_key_state_t *states, uint8_t key_count) {
    if (tctx == NULL || cals == NULL || states == NULL || key_count == 0U ||
        key_count > CFW_MATRIX_KEY_COUNT) {
        return 0;
    }

    int16_t rail_step = cfw_hall_thermal_guard_rail(tctx, cals, states, key_count);
    if (rail_step != 0) {
        return rail_step;
    }

    int16_t diffs[CFW_MATRIX_KEY_COUNT];
    uint8_t cand_count = 0U;

    /* 1. 收集所有未按壓且偏移位於溫漂合理帶 (±40 LSB) 內之候選靜止鍵 */
    for (uint8_t k = 0U; k < key_count; ++k) {
        if (!cals[k].initialized || !states[k].filter_primed) {
            continue;
        }
        if (states[k].pressed || states[k].rt_active) {
            continue;
        }
        int16_t diff = (int16_t)((int32_t)states[k].filtered_adc - (int32_t)cals[k].baseline_adc);
        if (diff >= -40 && diff <= 40) {
            diffs[cand_count++] = diff;
        }
    }

    int16_t applied_step = 0;
    /* 至少過半數鍵處於靜止候選狀態才執行共模中位數補償，杜絕多鍵同時輕壓誤判 */
    uint8_t min_cands = (key_count >= 4U) ? (uint8_t)((key_count + 1U) >> 1) : 1U;
    if (cand_count >= min_cands) {
        /* 插入排序（最多 61 元素，每 250ms 執行一次 < 2 µs）求精確中位數 */
        for (uint8_t i = 1U; i < cand_count; ++i) {
            int16_t key = diffs[i];
            int16_t j = (int16_t)i - 1;
            while (j >= 0 && diffs[j] > key) {
                diffs[j + 1] = diffs[j];
                j--;
            }
            diffs[j + 1] = key;
        }
        int16_t median = diffs[cand_count >> 1];
        /* 超過 ±2 LSB 遲滯門檻才雙向步進 ±1 LSB（同時平移 baseline 與 bottom 維持跨度） */
        if (median >= 2) {
            applied_step = 1;
        } else if (median <= -2) {
            applied_step = -1;
        }
        if (applied_step != 0) {
            for (uint8_t k = 0U; k < key_count; ++k) {
                if (!cals[k].initialized) {
                    continue;
                }
                cals[k].baseline_adc = clamp_u12_shift(cals[k].baseline_adc, applied_step);
                cals[k].bottom_adc = clamp_u12_shift(cals[k].bottom_adc, applied_step);
                cals[k].cached_span = 0U;
            }
            tctx->common_shift_lsb = (int16_t)(tctx->common_shift_lsb + applied_step);
        }
    }

    /* 2. 單鍵雙向穩態慢追蹤：解決個別靠近發熱源（MCU/LDO）軸體之局部殘餘向下漂移 */
    for (uint8_t k = 0U; k < key_count; ++k) {
        if (!cals[k].initialized || !states[k].filter_primed || states[k].pressed ||
            states[k].rt_active) {
            cals[k].steady_below_cnt = 0U;
            continue;
        }
        uint16_t filt = states[k].filtered_adc;
        int32_t press_dir_delta = cals[k].press_decreases
                                      ? ((int32_t)cals[k].baseline_adc - (int32_t)filt)
                                      : ((int32_t)filt - (int32_t)cals[k].baseline_adc);
        if (press_dir_delta >= 2 && press_dir_delta <= 12) {
            int32_t jitter = (int32_t)filt - (int32_t)cals[k].steady_ref_adc;
            if (jitter < 0) {
                jitter = -jitter;
            }
            if (jitter <= 2) {
                if (++cals[k].steady_below_cnt >= 16U) {
                    /* 連續 16 窗（4.0 秒）紋絲不動且微偏於靜止帶內：往按壓方向慢調 1 LSB */
                    int16_t step = cals[k].press_decreases ? -1 : 1;
                    cals[k].baseline_adc = clamp_u12_shift(cals[k].baseline_adc, step);
                    cals[k].bottom_adc = clamp_u12_shift(cals[k].bottom_adc, step);
                    cals[k].cached_span = 0U;
                    cals[k].steady_below_cnt = 0U;
                    cals[k].steady_ref_adc = filt;
                }
            } else {
                cals[k].steady_ref_adc = filt;
                cals[k].steady_below_cnt = 0U;
            }
        } else {
            cals[k].steady_ref_adc = filt;
            cals[k].steady_below_cnt = 0U;
        }
    }

    tctx->update_count++;
    return applied_step;
}

void cfw_hall_thermal_update_sensors(cfw_hall_thermal_ctx_t *tctx, cfw_hall_calibration_t *cals,
                                     uint8_t key_count, int16_t temp_c_x10, uint16_t vdda_mv) {
    if (tctx == NULL || vdda_mv < 2400U || vdda_mv > 3800U || temp_c_x10 < -400 ||
        temp_c_x10 > 1250) {
        return;
    }

    if (!tctx->sensors_primed) {
        tctx->ref_temp_c_x10 = temp_c_x10;
        tctx->cur_temp_c_x10 = temp_c_x10;
        tctx->ref_vdda_mv = vdda_mv;
        tctx->cur_vdda_mv = vdda_mv;
        tctx->span_scale_permille = 1000U;
        tctx->sensors_primed = true;
        return;
    }

    /* 平滑濾波（alpha = 1/4）消除單次內建感測器採樣抖動 */
    int32_t dt_step = ((int32_t)temp_c_x10 - (int32_t)tctx->cur_temp_c_x10) / 4;
    if (dt_step == 0 && temp_c_x10 != tctx->cur_temp_c_x10) {
        dt_step = (temp_c_x10 > tctx->cur_temp_c_x10) ? 1 : -1;
    }
    tctx->cur_temp_c_x10 = (int16_t)((int32_t)tctx->cur_temp_c_x10 + dt_step);

    int32_t dv_step = ((int32_t)vdda_mv - (int32_t)tctx->cur_vdda_mv) / 4;
    if (dv_step == 0 && vdda_mv != tctx->cur_vdda_mv) {
        dv_step = (vdda_mv > tctx->cur_vdda_mv) ? 1 : -1;
    }
    tctx->cur_vdda_mv = (uint16_t)((int32_t)tctx->cur_vdda_mv + dv_step);

    /*
     * 綜合跨度溫壓係數（千分比）：
     *   - 釹鐵硼磁鐵熱係數約 -0.12% / °C = 每 0.1 °C 變化 -0.00012 = -12 / 100000
     *   - 霍爾元件 Ratiometric 比例隨 VDDA 等比例縮放：cur_vdda / ref_vdda
     *   - 嚴格鉗位於 920..1080 千分比（±8%），避免異常讀值破壞鍵程
     */
    int32_t delta_t_x10 = (int32_t)tctx->cur_temp_c_x10 - (int32_t)tctx->ref_temp_c_x10;
    int32_t temp_permille = 1000 - ((delta_t_x10 * 12) / 100);
    int32_t combined =
        (temp_permille * (int32_t)tctx->cur_vdda_mv + (int32_t)(tctx->ref_vdda_mv >> 1)) /
        (int32_t)tctx->ref_vdda_mv;
    if (combined < 920) {
        combined = 920;
    } else if (combined > 1080) {
        combined = 1080;
    }
    uint16_t prev_scale = (tctx->span_scale_permille >= 920U && tctx->span_scale_permille <= 1080U)
                              ? tctx->span_scale_permille
                              : 1000U;
    uint16_t new_scale = (uint16_t)combined;
    if (new_scale == prev_scale) {
        return;
    }
    tctx->span_scale_permille = new_scale;

    if (cals == NULL || key_count == 0U || key_count > CFW_MATRIX_KEY_COUNT) {
        return;
    }
    for (uint8_t k = 0U; k < key_count; ++k) {
        if (!cals[k].initialized || cals[k].nominal_span < 64U) {
            continue;
        }
        uint16_t cur_span = calc_span(&cals[k]);
        uint32_t expected_span =
            ((uint32_t)cals[k].nominal_span * (uint32_t)prev_scale + 500U) / 1000U;
        if ((uint32_t)cur_span > expected_span + 1U) {
            /* 使用者曾壓底擴展 bottom_adc：反推並同步更新 nominal_span，避免溫補覆寫實測極值 */
            uint32_t expanded_nom =
                ((uint32_t)cur_span * 1000U + (uint32_t)(prev_scale >> 1)) / (uint32_t)prev_scale;
            cals[k].nominal_span = (expanded_nom > 4095U) ? 4095U : (uint16_t)expanded_nom;
        }
        uint32_t target_span =
            ((uint32_t)cals[k].nominal_span * (uint32_t)new_scale + 500U) / 1000U;
        if (target_span < 64U) {
            target_span = 64U;
        }
        if (cals[k].press_decreases) {
            cals[k].bottom_adc = (cals[k].baseline_adc > target_span)
                                     ? (uint16_t)(cals[k].baseline_adc - target_span)
                                     : 0U;
        } else {
            uint32_t b = (uint32_t)cals[k].baseline_adc + target_span;
            cals[k].bottom_adc = (b > 4095U) ? 4095U : (uint16_t)b;
        }
        cals[k].cached_span = 0U;
    }
}

bool cfw_hall_process_sample(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                             uint16_t raw_adc, const cfw_hall_config_t *cfg, uint16_t assumed_span,
                             uint16_t noise_band) {
    return cfw_hall_process_sample_ex(state, cal, raw_adc, cfg, NULL, assumed_span, noise_band, 0U);
}
