#include <Arduino.h>
#include <esp_task_wdt.h>
#include <esp_random.h>
#include "airfoil_core.h"

SET_LOOP_TASK_STACK_SIZE(32768);

#define SIGNAL_OUT_PIN 18
#define SIGNAL_IN_PIN  21
#define PWM_FREQ_HZ    20000
#define PWM_RES_BITS   10
#define PWM_DUTY_MAX   1023u

static float g_tx_signal = 0.0f;
static float g_base_signal = 0.50f;
static float g_drift_vel   = 0.0f;

static volatile uint32_t g_rise_cc = 0;
static volatile uint32_t g_high_cc = 0;
static volatile uint32_t g_period_cc = 0;
static volatile uint32_t g_last_edge_us = 0;

static void IRAM_ATTR pwm_capture_isr(void)
{
    uint32_t now_cc = esp_cpu_get_cycle_count();
    g_last_edge_us = micros();

    if (digitalRead(SIGNAL_IN_PIN) == HIGH)
    {
        uint32_t period = now_cc - g_rise_cc;
        if (period > 1000u && period < 100000u) // Valid ~20 kHz window (240 MHz CPU = 12,000 cycles/period)
        {
            g_period_cc = period;
        }
        g_rise_cc = now_cc;
    }
    else
    {
        g_high_cc = now_cc - g_rise_cc;
    }
}

static float next_realistic_tx_signal(void)
{
    auto rand_bipolar = []() -> float {
        return ((float)(esp_random() & 0xFFFFu) / 32767.5f) - 1.0f;
    };

    g_drift_vel = 0.85f * g_drift_vel + 0.025f * rand_bipolar();
    g_base_signal += g_drift_vel;

    if (g_base_signal > 0.98f) { g_base_signal = 0.98f; g_drift_vel = -fabsf(g_drift_vel); }
    if (g_base_signal < 0.02f) { g_base_signal = 0.02f; g_drift_vel =  fabsf(g_drift_vel); }

    float noisy = g_base_signal + 0.015f * rand_bipolar();
    if (noisy < 0.0f) noisy = 0.0f;
    if (noisy > 1.0f) noisy = 1.0f;
    return noisy;
}

static void hal_init(void)
{
    ledcAttach(SIGNAL_OUT_PIN, PWM_FREQ_HZ, PWM_RES_BITS);
    ledcWrite(SIGNAL_OUT_PIN, 0);

    pinMode(SIGNAL_IN_PIN, INPUT_PULLDOWN);
    attachInterrupt(digitalPinToInterrupt(SIGNAL_IN_PIN), pwm_capture_isr, CHANGE);
}

static void hal_write_tx_signal(float level_0_to_1)
{
    if (level_0_to_1 < 0.0f) level_0_to_1 = 0.0f;
    if (level_0_to_1 > 1.0f) level_0_to_1 = 1.0f;
    ledcWrite(SIGNAL_OUT_PIN, (uint32_t)(level_0_to_1 * (float)PWM_DUTY_MAX));
}

static float hal_read_rx_signal(void)
{
    // If no PWM edges arrived in the last 2 ms, pin is static DC (0% or 100%)
    if ((micros() - g_last_edge_us) > 2000u)
    {
        return (digitalRead(SIGNAL_IN_PIN) == HIGH) ? 1.0f : 0.0f;
    }

    noInterrupts();
    uint32_t high = g_high_cc;
    uint32_t period = g_period_cc;
    interrupts();

    if (period == 0u) return 0.0f;
    float duty = (float)high / (float)period;
    if (duty < 0.0f) duty = 0.0f;
    if (duty > 1.0f) duty = 1.0f;
    return duty;
}


void setup()
{
    Serial.begin(115200);
    delay(1000);

    hal_init();

    Serial.printf("Free heap before model init: %u bytes\r\n", ESP.getFreeHeap());
    if (!airfoil_core_init())
    {
        while (true)
        {
            Serial.println("ERROR: Failed to initialize Airfoil model on ESP32!");
            delay(1000);
        }
    }

    unsigned int weights = airfoil_core_weight_count();
    Serial.printf("Model initialized! Weights=%u (~%.1f KB) | Free heap=%u bytes\r\n",
                  weights, (weights * sizeof(float)) / 1024.0f, ESP.getFreeHeap());
}

void loop()
{
    g_tx_signal = next_realistic_tx_signal();
    hal_write_tx_signal(g_tx_signal);
    delay(5);

    float rx_signal = hal_read_rx_signal();
    airfoil_step_result_t res;

    uint32_t t0 = micros();
    if (airfoil_core_predict_step(rx_signal, &res))
    {
        uint32_t infer_us = micros() - t0;
        Serial.printf("GPIO18=%.3f -> GPIO21=%.3f | SPL=%.3f dB | COG=%.4f | RespV=%.3f V | infer=%lu us\r\n",
                      g_tx_signal, rx_signal,
                      res.physical_spl, res.calibrated_cog, res.response_voltage,
                      (unsigned long)infer_us);
    }
    delay(500);
}