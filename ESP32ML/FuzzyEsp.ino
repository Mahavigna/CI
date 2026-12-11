#if defined(ARDUINO) || defined(ESP_PLATFORM)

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

static float g_tx_signal   = 0.0f;
static float g_base_signal = 0.50f;
static float g_drift_vel   = 0.0f;

static volatile uint32_t g_rise_cc      = 0;
static volatile uint32_t g_high_cc      = 0;
static volatile uint32_t g_period_cc    = 0;
static volatile uint32_t g_last_edge_us = 0;

static void IRAM_ATTR pwm_capture_isr(void)
{
    uint32_t now_cc = esp_cpu_get_cycle_count();
    g_last_edge_us = micros();

    if (digitalRead(SIGNAL_IN_PIN) == HIGH)
    {
        uint32_t period = now_cc - g_rise_cc;
        if (period > 1000u && period < 100000u)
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
    Serial.setTimeout(50);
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
    if (Serial.available())
    {
        String line = Serial.readStringUntil('\n');
        line.trim();
        float in[5];
        if (sscanf(line.c_str(), "EVAL %f %f %f %f %f", &in[0], &in[1], &in[2], &in[3], &in[4]) == 5)
        {
            hal_write_tx_signal(in[0]);
            delayMicroseconds(300);
            float rx_measured = hal_read_rx_signal();

            float hw_inputs[5] = { rx_measured, in[1], in[2], in[3], in[4] };
            airfoil_step_result_t res;
            uint32_t t0 = micros();
            if (airfoil_core_predict_step_5d(hw_inputs, &res))
            {
                uint32_t infer_us = micros() - t0;
                Serial.printf("RES %.6f %.6f %.6f %.6f %lu\n",
                              rx_measured, res.calibrated_cog, res.physical_spl,
                              res.response_voltage, (unsigned long)infer_us);
            }
            return;
        }
    }

    g_tx_signal = next_realistic_tx_signal();
    hal_write_tx_signal(g_tx_signal);
    delay(5);

    float rx_signal = hal_read_rx_signal();
    airfoil_step_result_t res;

    uint32_t t0 = micros();
    if (airfoil_core_predict_step(rx_signal, &res))
    {
        uint32_t infer_us = micros() - t0;
        Serial.printf("GPIO18_TX=%.3f -> GPIO21_RX=%.3f | SPL=%.3f dB | COG=%.4f | RespV=%.3f V | infer=%lu us\r\n",
                      g_tx_signal, rx_signal,
                      res.physical_spl, res.calibrated_cog, res.response_voltage,
                      (unsigned long)infer_us);
    }
    delay(500);
}

#else

#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <termios.h>
#include <unistd.h>
#include "airfoil_core.h"

static int g_serial_fd = -1;

static float query_live_esp32(const float inputs[5])
{
    static size_t count = 0;
    char tx[128], rx[256];
    int n = snprintf(tx, sizeof(tx), "EVAL %.6f %.6f %.6f %.6f %.6f\n",
                     inputs[0], inputs[1], inputs[2], inputs[3], inputs[4]);

    for (int attempt = 0; attempt < 5; ++attempt)
    {
        ssize_t w = write(g_serial_fd, tx, (size_t)n);
        (void)w;
        tcdrain(g_serial_fd);

        for (int tries = 0; tries < 3; ++tries)
        {
            size_t pos = 0;
            char ch;
            while (pos + 1 < sizeof(rx) && read(g_serial_fd, &ch, 1) == 1)
            {
                rx[pos++] = ch;
                if (ch == '\n') break;
            }
            rx[pos] = '\0';

            float rx_meas = 0.0f, cog = 0.0f, spl = 0.0f, resp_v = 0.0f;
            unsigned long infer_us = 0;
            if (sscanf(rx, "RES %f %f %f %f %lu", &rx_meas, &cog, &spl, &resp_v, &infer_us) == 5)
            {
                if (++count % 100 == 0)
                {
                    fprintf(stderr, "  [Live ESP32] %zu points | TX=%.2f -> RX=%.3f | COG=%.4f | SPL=%.2f dB\n",
                            count, inputs[0], rx_meas, cog, spl);
                }
                return cog;
            }
        }
    }

    fprintf(stderr, "ERROR: ESP32 did not respond to EVAL.\n");
    return 0.0f;
}

int main(int argc, char **argv)
{
    const char *port = (argc > 1) ? argv[1] : "/dev/ttyUSB0";
    g_serial_fd = open(port, O_RDWR | O_NOCTTY | O_SYNC);
    if (g_serial_fd < 0)
    {
        fprintf(stderr, "Failed to open %s\n", port);
        return 1;
    }

    struct termios tty;
    memset(&tty, 0, sizeof(tty));
    tcgetattr(g_serial_fd, &tty);
    cfsetospeed(&tty, B115200);
    cfsetispeed(&tty, B115200);
    tty.c_cflag = (tty.c_cflag & ~CSIZE) | CS8 | CLOCAL | CREAD;
    tty.c_cflag &= ~(PARENB | PARODD | CSTOPB | CRTSCTS | HUPCL);
    tty.c_lflag = 0;
    tty.c_oflag = 0;
    tty.c_iflag = 0;
    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 1;
    tcsetattr(g_serial_fd, TCSANOW, &tty);

    sleep(2);
    tcflush(g_serial_fd, TCIOFLUSH);

    airfoil_core_set_live_evaluator(query_live_esp32);
    bool ok = airfoil_core_run_live_sweep();
    close(g_serial_fd);
    return ok ? 0 : 1;
}

#endif
