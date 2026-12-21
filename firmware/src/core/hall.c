#include "cfw/hall.h"

#include "cfw/board_config.h"

#include <stddef.h>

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
    cfg->rapid_trigger_enable = false;
    cfg->continuous_rt = false;
}

void cfw_hall_state_init(cfw_hall_key_state_t *state) {
    if (state == NULL) {
        return;
    }
    state->travel_cmm = 0U;
    state->extremum_cmm = 0U;
    state->analog_u8 = 0U;
    state->pressed = false;
    state->rt_active = false;
}

void cfw_hall_cal_init(cfw_hall_calibration_t *cal, bool press_decreases) {
    if (cal == NULL) {
        return;
    }
    cal->baseline_adc = 0U;
    cal->bottom_adc = 0U;
    cal->press_decreases = press_decreases;
    cal->initialized = false;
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
        return;
    }

    if (cal->press_decreases) {
        /* 若讀值高於基準值，緩慢或立即追隨靜止基準漂移 */
        if (raw_adc > cal->baseline_adc) {
            uint16_t diff = (uint16_t)(raw_adc - cal->baseline_adc);
            if (diff <= noise_band) {
                cal->baseline_adc = raw_adc;
            } else {
                cal->baseline_adc = (uint16_t)(cal->baseline_adc + 1U);
            }
        }
        /* 若壓得比目前紀錄更深，自動擴展底端校準極值 */
        if (raw_adc < cal->bottom_adc) {
            cal->bottom_adc = raw_adc;
        }
    } else {
        if (raw_adc < cal->baseline_adc) {
            uint16_t diff = (uint16_t)(cal->baseline_adc - raw_adc);
            if (diff <= noise_band) {
                cal->baseline_adc = raw_adc;
            } else {
                cal->baseline_adc = (uint16_t)(cal->baseline_adc - 1U);
            }
        }
        if (raw_adc > cal->bottom_adc) {
            cal->bottom_adc = raw_adc;
        }
    }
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

bool cfw_hall_update(cfw_hall_key_state_t *state, uint16_t travel_cmm,
                     const cfw_hall_config_t *cfg) {
    if (state == NULL || cfg == NULL) {
        return false;
    }

    uint16_t clamped = travel_cmm;
    if (clamped > cfg->full_travel_cmm) {
        clamped = cfg->full_travel_cmm;
    }
    state->travel_cmm = clamped;

    /* 同步更新 Wooting Analog SDK 使用之 0..255 正規化類比深度 */
    if (cfg->full_travel_cmm > 0U) {
        uint32_t a8 = ((uint32_t)clamped * 255U) / (uint32_t)cfg->full_travel_cmm;
        state->analog_u8 = (a8 > 255U) ? 255U : (uint8_t)a8;
    } else {
        state->analog_u8 = 0U;
    }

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

    /* 動態追蹤按壓極值與釋放極值 */
    if (state->pressed) {
        if (clamped > state->extremum_cmm) {
            state->extremum_cmm = clamped;
        } else if ((uint16_t)(state->extremum_cmm - clamped) >= cfg->rt_release_cmm) {
            state->pressed = false;
            state->extremum_cmm = clamped;
        }
    } else {
        if (clamped < state->extremum_cmm) {
            state->extremum_cmm = clamped;
        } else if ((uint16_t)(clamped - state->extremum_cmm) >= cfg->rt_press_cmm) {
            state->pressed = true;
            state->extremum_cmm = clamped;
        }
    }

    return state->pressed;
}

bool cfw_hall_process_sample(cfw_hall_key_state_t *state, cfw_hall_calibration_t *cal,
                             uint16_t raw_adc, const cfw_hall_config_t *cfg, uint16_t assumed_span,
                             uint16_t noise_band) {
    if (state == NULL || cal == NULL || cfg == NULL) {
        return false;
    }
    cfw_hall_cal_track(cal, raw_adc, assumed_span, noise_band);
    uint16_t raw_travel = cfw_hall_adc_to_travel_cmm(raw_adc, cal, cfg->full_travel_cmm);
    uint16_t effective = cfw_hall_apply_deadzone(raw_travel, cfg);
    return cfw_hall_update(state, effective, cfg);
}
