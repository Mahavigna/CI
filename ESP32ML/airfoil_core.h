#ifndef AIRFOIL_CORE_H
#define AIRFOIL_CORE_H

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct {
    float physical_spl;
    float calibrated_cog;
    float response_voltage;
    float activations[3];
} airfoil_step_result_t;

bool airfoil_core_init(void);
unsigned int airfoil_core_weight_count(void);
bool airfoil_core_predict_step(float rx_signal, airfoil_step_result_t *out);
bool airfoil_core_predict_step_5d(const float normalized_inputs[5], airfoil_step_result_t *out);

#if !defined(ARDUINO) && !defined(ESP_PLATFORM)
void airfoil_core_set_live_evaluator(float (*fn)(const float inputs[5]));
bool airfoil_core_run_live_sweep(void);
#endif

#ifdef __cplusplus
}
#endif

#endif
