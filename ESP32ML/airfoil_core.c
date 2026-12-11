#include "airfoil_core.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(ARDUINO) || defined(ESP_PLATFORM)
#define FUZZY_ESP32
#endif

#define FUZZY_MAX_RULES 32u
#define FUZZY_MAX_VALUES 16u
#define FUZZY_NEURON_MAX_EXPRESSIONS 256u
#define FUZZY_IMPLEMENTATION
#include "../fuzzy.h"
#include "airfoil_weights.h"

#define INPUT_DIMENSIONS 5u
#define OUTPUT_CONSEQUENT_COUNT 3u
#define OUTPUT_MINIMUM 0.0f
#define OUTPUT_MAXIMUM 1.0f
#define OUTPUT_STEP 0.01f
#define HIDDEN_WIDTH 64u
#define HIDDEN_LAYER_COUNT 6u

#define RESPONSE_VOLTAGE_MINIMUM 0.0f
#define RESPONSE_VOLTAGE_MAXIMUM 5.0f
#define RESPONSE_VOLTAGE_STEP 0.05f

FUZZY_VAR(airfoil_output_low, FUZZY_SHAPE_GAUSSIAN, 1.0f, 0.15f, 0.20f)
FUZZY_VAR(airfoil_output_medium, FUZZY_SHAPE_GAUSSIAN, 1.0f, 0.50f, 0.20f)
FUZZY_VAR(airfoil_output_high, FUZZY_SHAPE_GAUSSIAN, 1.0f, 0.85f, 0.20f)

FUZZY_VAR(response_voltage_low, FUZZY_SHAPE_RAMP, 1.0f, 0.0f, 2.5f, false)
FUZZY_VAR(response_voltage_medium, FUZZY_SHAPE_TRIANGLE, 1.0f, 0.0f, 2.5f, 5.0f)
FUZZY_VAR(response_voltage_high, FUZZY_SHAPE_RAMP, 1.0f, 2.5f, 5.0f, true)

typedef struct {
    const fuzzy_output_function_t *memberships;
    size_t membership_count;
    float minimum;
    float maximum;
    float step;
    float gain;
    float bias;
} esp32_output_pipeline_t;

static const fuzzy_output_function_t airfoil_output_memberships[OUTPUT_CONSEQUENT_COUNT] = {
    airfoil_output_low,
    airfoil_output_medium,
    airfoil_output_high
};

static esp32_output_pipeline_t airfoil_output = {
    airfoil_output_memberships,
    OUTPUT_CONSEQUENT_COUNT,
    OUTPUT_MINIMUM,
    OUTPUT_MAXIMUM,
    OUTPUT_STEP,
    1.0f,
    0.0f
};

static fuzzy_neuron_network_t *g_model = NULL;

static float decode_output_cog(const esp32_output_pipeline_t *pipeline, const float activations[OUTPUT_CONSEQUENT_COUNT])
{
    fuzzy_rules_t rules;
    rules.count = 0u;
    for (size_t i = 0u; i < pipeline->membership_count; ++i) {
        FUZZY_RULE_ADD(&rules, activations[i], pipeline->memberships[i]);
    }
    float raw = fuzzy_rules_defuzzify(&rules, pipeline->minimum, pipeline->maximum, pipeline->step, FUZZY_DEFUZZ_COG);
    float calibrated = pipeline->gain * raw + pipeline->bias;
    if (calibrated < pipeline->minimum) return pipeline->minimum;
    if (calibrated > pipeline->maximum) return pipeline->maximum;
    return calibrated;
}

static float compute_response_voltage(const float activations[OUTPUT_CONSEQUENT_COUNT])
{
    fuzzy_rules_t rules;
    rules.count = 0u;
    FUZZY_RULE_ADD(&rules, activations[0], response_voltage_low);
    FUZZY_RULE_ADD(&rules, activations[1], response_voltage_medium);
    FUZZY_RULE_ADD(&rules, activations[2], response_voltage_high);
    return fuzzy_rules_defuzzify(&rules, RESPONSE_VOLTAGE_MINIMUM, RESPONSE_VOLTAGE_MAXIMUM, RESPONSE_VOLTAGE_STEP, FUZZY_DEFUZZ_COG);
}

bool airfoil_core_init(void)
{
    static const char *premise_names[INPUT_DIMENSIONS * 2u] = {
        "frequency_low", "frequency_high",
        "attack_low", "attack_high",
        "chord_low", "chord_high",
        "velocity_low", "velocity_high",
        "displacement_low", "displacement_high"
    };

    fuzzy_neuron_network_t *model = calloc(1u, sizeof(*model));
    if (model == NULL) return false;

    fuzzy_neuron_init(model, INPUT_DIMENSIONS, OUTPUT_CONSEQUENT_COUNT);
    fuzzy_neuron_set_logic_method(model, FUZZY_LOGIC_STANDARD);

    for (size_t i = 0u; i < INPUT_DIMENSIONS * 2u; ++i)
    {
        size_t input_idx = i / 2u;
        float default_params[2] = { (i % 2u == 0u) ? 0.25f : 0.75f, 0.30f };
        size_t p = fuzzy_neuron_add_premise(
            model, premise_names[i], input_idx, FUZZY_SHAPE_GAUSSIAN,
            1.0f, 0x3u, 0.0f, 1.0f, 2u, default_params
        );
        if (p == (size_t)-1) return false;
        if (fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_MEMBERSHIP, 0u, 0u, p) == (size_t)-1) return false;
    }

    size_t r0 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, 0u, 2u, 0u);
    r0 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, r0, 4u, 0u);
    r0 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, r0, 6u, 0u);
    r0 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, r0, 8u, 0u);
    fuzzy_neuron_add_trainable_rule(model, "rule_0", r0, 0u);

    size_t r1 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, 1u, 2u, 0u);
    r1 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, r1, 4u, 0u);
    fuzzy_neuron_add_trainable_rule(model, "rule_1", r1, 1u);

    size_t r2 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_OR, 3u, 9u, 0u);
    fuzzy_neuron_add_trainable_rule(model, "rule_2", r2, 2u);

    size_t r3 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, 5u, 7u, 0u);
    fuzzy_neuron_add_trainable_rule(model, "rule_3", r3, 2u);

    size_t r4_a = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, 1u, 7u, 0u);
    size_t r4_b = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_AND, 3u, 9u, 0u);
    size_t r4 = fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_OR, r4_a, r4_b, 0u);
    fuzzy_neuron_add_trainable_rule(model, "rule_4", r4, 2u);

    for (size_t l = 0u; l < HIDDEN_LAYER_COUNT; ++l)
    {
        if (!fuzzy_neuron_add_layer(model, HIDDEN_WIDTH, FUZZY_NEURON_TANH)) return false;
    }
    if (!fuzzy_neuron_add_layer(model, OUTPUT_CONSEQUENT_COUNT, FUZZY_NEURON_SIGMOID)) return false;

    size_t source_count = model->rule_count;
    size_t weight_offset = 0u;
    size_t bias_offset = 0u;
    model->neuron_count = model->rule_count;

    for (size_t l = 0u; l < model->layer_count; ++l)
    {
        model->layers[l].weight_offset = weight_offset;
        model->layers[l].bias_offset = bias_offset;
        weight_offset += source_count * model->layers[l].count;
        bias_offset += model->layers[l].count;
        model->neuron_count += model->layers[l].count;
        source_count = model->layers[l].count;
    }

    model->weight_count = weight_offset;
    model->bias_count = bias_offset;
    if (model->weight_count != AIRFOIL_WEIGHT_COUNT || model->bias_count != AIRFOIL_BIAS_COUNT) {
        return false;
    }

    model->weights = (float *)AIRFOIL_WEIGHTS;
    model->biases = calloc(model->bias_count, sizeof(float));
    model->activations = calloc(model->neuron_count, sizeof(float));
    model->deltas = calloc(model->neuron_count, sizeof(float));

    if (model->biases == NULL || model->activations == NULL || model->deltas == NULL) return false;

    memcpy(model->biases, AIRFOIL_BIASES, sizeof(AIRFOIL_BIASES));
    memcpy(model->premise_parameters, AIRFOIL_PREMISE_PARAMS, sizeof(AIRFOIL_PREMISE_PARAMS));
    model->trainable_fuzzy = true;

    airfoil_output.gain = AIRFOIL_OUT_GAIN;
    airfoil_output.bias = AIRFOIL_OUT_BIAS;

    model->compiled = true;
    g_model = model;
    return true;
}

unsigned int airfoil_core_weight_count(void)
{
    return g_model ? (unsigned int)g_model->weight_count : 0u;
}

bool airfoil_core_predict_step_5d(const float normalized_inputs[INPUT_DIMENSIONS], airfoil_step_result_t *out)
{
    if (g_model == NULL || normalized_inputs == NULL || out == NULL) return false;

    if (!fuzzy_neuron_predict(g_model, normalized_inputs, out->activations)) {
        return false;
    }

    out->calibrated_cog = decode_output_cog(&airfoil_output, out->activations);
    out->physical_spl = AIRFOIL_TGT_MIN + out->calibrated_cog * (AIRFOIL_TGT_MAX - AIRFOIL_TGT_MIN);
    out->response_voltage = compute_response_voltage(out->activations);
    return true;
}

bool airfoil_core_predict_step(float rx_signal, airfoil_step_result_t *out)
{
    float normalized_inputs[INPUT_DIMENSIONS] = {
        rx_signal,
        0.3f,
        0.5f,
        0.6f,
        0.2f
    };
    return airfoil_core_predict_step_5d(normalized_inputs, out);
}

#ifndef FUZZY_ESP32

static float (*g_live_esp32_eval)(const float inputs[5]) = NULL;

void airfoil_core_set_live_evaluator(float (*fn)(const float inputs[5]))
{
    g_live_esp32_eval = fn;
}

static float eval_live_esp32_point(const float inputs[], size_t input_count, float cog_step)
{
    (void)input_count;
    (void)cog_step;
    return g_live_esp32_eval ? g_live_esp32_eval(inputs) : 0.0f;
}

bool airfoil_core_run_live_sweep(void)
{
    return FUZZY_COG_SWEEP_RANGE(
        "airfoil_esp32_live_sweep",
        "Airfoil Live ESP32 Sweep",
        eval_live_esp32_point,
        OUTPUT_STEP,
        OUTPUT_MINIMUM,
        OUTPUT_MAXIMUM,
        FUZZY_SWEEP_DIMENSION("frequency",    0.0f, 1.0f, 0.10f),
        FUZZY_SWEEP_DIMENSION("attack",       0.0f, 1.0f, 0.10f),
        FUZZY_SWEEP_DIMENSION("chord",        0.0f, 1.0f, 0.50f),
        FUZZY_SWEEP_DIMENSION("velocity",     0.0f, 1.0f, 0.50f),
        FUZZY_SWEEP_DIMENSION("displacement", 0.0f, 1.0f, 0.50f)
    );
}

#endif
