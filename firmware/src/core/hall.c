#include "cfw/hall.h"

#include <stddef.h>

void cfw_hall_state_init(cfw_hall_key_state_t *state) {
    if (state == NULL) {
        return;
    }
    state->travel_cmm = 0U;
    state->extremum_cmm = 0U;
    state->pressed = false;
    state->rt_active = false;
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
