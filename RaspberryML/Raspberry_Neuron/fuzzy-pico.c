#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "pico/stdlib.h"
#include "hardware/pwm.h"

#define FUZZY_MAX_RULES 32u
#define FUZZY_MAX_VALUES 16u
#define FUZZY_NEURON_MAX_EXPRESSIONS 256u
#define FUZZY_IMPLEMENTATION
#include "../../fuzzy.h"
#include "airfoil_weights.h"

#define INPUT_DIMENSIONS 5u
#define OUTPUT_CONSEQUENT_COUNT 3u
#define OUTPUT_MINIMUM 0.0f
#define OUTPUT_MAXIMUM 1.0f
#define OUTPUT_STEP 0.01f
#define HIDDEN_WIDTH 64u
#define HIDDEN_LAYER_COUNT 29u

#define RESPONSE_VOLTAGE_MINIMUM 0.0f
#define RESPONSE_VOLTAGE_MAXIMUM 5.0f
#define RESPONSE_VOLTAGE_STEP 0.05f

#define SIGNAL_OUT_PIN 1u   // GP1: Creates outgoing PWM signal
#define SIGNAL_IN_PIN  2u   // GP2: Receives incoming signal (jumper GP1 -> GP2)
#define PWM_WRAP_MAX   1000u

/* ==========================================================
 * Membership functions (Output & Deployment Voltage)
 * ========================================================== */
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
} pico_output_pipeline_t;

static const fuzzy_output_function_t airfoil_output_memberships[OUTPUT_CONSEQUENT_COUNT] = {
    airfoil_output_low,
    airfoil_output_medium,
    airfoil_output_high
};

static pico_output_pipeline_t airfoil_output = {
    airfoil_output_memberships,
    OUTPUT_CONSEQUENT_COUNT,
    OUTPUT_MINIMUM,
    OUTPUT_MAXIMUM,
    OUTPUT_STEP,
    1.0f,
    0.0f
};

static float decode_output_cog(const pico_output_pipeline_t *pipeline, const float activations[OUTPUT_CONSEQUENT_COUNT])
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

/* ==========================================================
 * GPIO HAL: GP1 Output Generator -> GP2 Receiver Input
 * ========================================================== */
static void hal_init(void)
{
    // GP1: PWM output signal (~125 kHz carrier so GP2 oversamples cleanly)
    gpio_set_function(SIGNAL_OUT_PIN, GPIO_FUNC_PWM);
    uint slice = pwm_gpio_to_slice_num(SIGNAL_OUT_PIN);
    pwm_set_wrap(slice, PWM_WRAP_MAX);
    pwm_set_enabled(slice, true);

    // GP2: Digital receiver input (pull-down prevents floating drift if wire is unplugged!)
    gpio_init(SIGNAL_IN_PIN);
    gpio_set_dir(SIGNAL_IN_PIN, GPIO_IN);
    gpio_pull_down(SIGNAL_IN_PIN);
}

static void hal_write_gp1_signal(float level_0_to_1)
{
    if (level_0_to_1 < 0.0f) level_0_to_1 = 0.0f;
    if (level_0_to_1 > 1.0f) level_0_to_1 = 1.0f;
    pwm_set_gpio_level(SIGNAL_OUT_PIN, (uint16_t)(level_0_to_1 * (float)PWM_WRAP_MAX));
}

// Measures the real incoming signal duty cycle on GP2 over 2000 fast samples (~1.5 ms)
static float hal_read_gp2_signal(void)
{
    uint32_t high_count = 0u;
    const uint32_t samples = 2000u;
    for (uint32_t i = 0u; i < samples; ++i)
    {
        if (gpio_get(SIGNAL_IN_PIN)) high_count++;
        busy_wait_us_32(1u);
    }
    return (float)high_count / (float)samples;
}

static void hal_read_normalized_inputs(float normalized_inputs[INPUT_DIMENSIONS], float *gp2_signal_out)
{
    float rx = hal_read_gp2_signal();
    *gp2_signal_out = rx;

    // Feed real GP2 receiver signal into frequency input (and keep other 4 inputs fixed/deterministic)
    normalized_inputs[0] = rx;   // frequency (live from GP2)
    normalized_inputs[1] = 0.3f; // attack (fixed baseline)
    normalized_inputs[2] = 0.5f; // chord (fixed baseline)
    normalized_inputs[3] = 0.6f; // velocity (fixed baseline)
    normalized_inputs[4] = 0.2f; // displacement (fixed baseline)
}

/* ==========================================================
 * Model Construction & Zero-RAM Flash Weight Binding
 * ========================================================== */
static fuzzy_neuron_network_t *airfoil_pico_create_and_load(void)
{
    static const char *premise_names[INPUT_DIMENSIONS * 2u] = {
        "frequency_low", "frequency_high",
        "attack_low", "attack_high",
        "chord_low", "chord_high",
        "velocity_low", "velocity_high",
        "displacement_low", "displacement_high"
    };

    fuzzy_neuron_network_t *model = calloc(1u, sizeof(*model));
    if (model == NULL) return NULL;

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
        if (p == (size_t)-1) return NULL;
        if (fuzzy_neuron_add_expression(model, FUZZY_NEURON_EXPRESSION_MEMBERSHIP, 0u, 0u, p) == (size_t)-1) return NULL;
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
        if (!fuzzy_neuron_add_layer(model, HIDDEN_WIDTH, FUZZY_NEURON_TANH)) return NULL;
    }
    if (!fuzzy_neuron_add_layer(model, OUTPUT_CONSEQUENT_COUNT, FUZZY_NEURON_SIGMOID)) return NULL;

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

    model->weights = (float *)AIRFOIL_WEIGHTS;
    model->biases = calloc(model->bias_count, sizeof(float));
    model->activations = calloc(model->neuron_count, sizeof(float));
    model->deltas = calloc(model->neuron_count, sizeof(float));

    if (model->biases == NULL || model->activations == NULL || model->deltas == NULL) return NULL;

    memcpy(model->biases, AIRFOIL_BIASES, sizeof(AIRFOIL_BIASES));
    memcpy(model->premise_parameters, AIRFOIL_PREMISE_PARAMS, sizeof(AIRFOIL_PREMISE_PARAMS));
    model->trainable_fuzzy = true;

    airfoil_output.gain = AIRFOIL_OUT_GAIN;
    airfoil_output.bias = AIRFOIL_OUT_BIAS;

    model->compiled = true;
    return model;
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

int main(void)
{
    stdio_init_all();
    hal_init();

    fuzzy_neuron_network_t *model = airfoil_pico_create_and_load();
    if (model == NULL)
    {
        while (true)
        {
            printf("ERROR: Failed to initialize Airfoil model on RP2040!\r\n");
            fflush(stdout);
            sleep_ms(1000);
        }
    }

    float normalized_inputs[INPUT_DIMENSIONS];
    float activations[OUTPUT_CONSEQUENT_COUNT];
    float gp1_tx_signal = 0.0f;
    float tx_step = 0.05f;
    uint32_t tick = 0u;

    while (true)
    {
        // 1. Generate real test signal on GP1 (sweeps 0.0 -> 1.0 -> 0.0)
        hal_write_gp1_signal(gp1_tx_signal);
        sleep_ms(5);

        // 2. Receive live signal on GP2 (if GP1->GP2 wire is unplugged, pull-down reads 0.000)
        float gp2_rx_signal = 0.0f;
        hal_read_normalized_inputs(normalized_inputs, &gp2_rx_signal);

        // 3. Run Fuzzy-Neuron inference on the received GP2 signal
        if (fuzzy_neuron_predict(model, normalized_inputs, activations))
        {
            float calibrated_cog = decode_output_cog(&airfoil_output, activations);
            float physical_spl = AIRFOIL_TGT_MIN + calibrated_cog * (AIRFOIL_TGT_MAX - AIRFOIL_TGT_MIN);
            float voltage = compute_response_voltage(activations);
            
            if (++tick % 5u == 0u)
            {
                printf("GP1_TX=%.2f -> GP2_RX=%.3f | SPL=%.3f dB | COG=%.4f | RespV=%.3f V | act=[%.2f, %.2f, %.2f]\r\n",
                gp1_tx_signal, gp2_rx_signal,
                physical_spl, calibrated_cog, voltage,
                activations[0], activations[1], activations[2]);
                fflush(stdout);

                // Step the GP1 generator signal each print cycle so you can see real response changes
                gp1_tx_signal += tx_step;
                
                if (gp1_tx_signal >= 1.0f) { gp1_tx_signal = 1.0f; tx_step = -0.05f; }
                if (gp1_tx_signal <= 0.0f) { gp1_tx_signal = 0.0f; tx_step =  0.05f; }
            }
        }
        sleep_ms(50);
    }
}