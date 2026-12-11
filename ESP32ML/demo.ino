// #include "driver/ledc.h"
// #include "esp_rom_sys.h"

// #define LED_PIN         2
// #define PWM_FREQ_HZ     5000
// #define PWM_RES         LEDC_TIMER_8_BIT
// #define FADE_DELAY_MS   1

// void setup() {
//     // 1. Configure PWM Timer (5 kHz, 8-bit resolution)
//     ledc_timer_config_t timer_conf = {
//         .speed_mode       = LEDC_LOW_SPEED_MODE,
//         .duty_resolution  = PWM_RES,
//         .timer_num        = LEDC_TIMER_0,
//         .freq_hz          = PWM_FREQ_HZ,
//         .clk_cfg          = LEDC_AUTO_CLK
//     };
//     ledc_timer_config(&timer_conf);

//     // 2. Bind PWM Channel to GPIO 2 (fields ordered strictly for C++)
//     ledc_channel_config_t channel_conf = {
//         .gpio_num       = LED_PIN,
//         .speed_mode     = LEDC_LOW_SPEED_MODE,
//         .channel        = LEDC_CHANNEL_0,
//         .intr_type      = LEDC_INTR_DISABLE,
//         .timer_sel      = LEDC_TIMER_0,
//         .duty           = 0,
//         .hpoint         = 0
//     };
//     ledc_channel_config(&channel_conf);
// }

// void loop() {
//     // Smoothly fade IN (0 to 255)
//     for (int duty = 0; duty <= 255; duty++) {
//         ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
//         ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
//         esp_rom_delay_us(FADE_DELAY_MS * 1000);
//     }

//     // Smoothly fade OUT (255 to 0)
//     for (int duty = 255; duty >= 0; duty--) {
//         ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
//         ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
//         esp_rom_delay_us(FADE_DELAY_MS * 1000);
//     }
// }


#include <Arduino.h>

const int ledPin = 2;       // GPIO 2 is usually the onboard blue LED on classic ESP32 boards
const int freq = 5000;      // 5 kHz PWM frequency
const int resolution = 8;   // 8-bit resolution (duty cycle values from 0 to 255)

void setup() {
  Serial.begin(115200);

  // Attach the pin to the PWM generator (ESP32 Core 3.x syntax)
  ledcAttach(ledPin, freq, resolution);
}

void loop() {
  // Smoothly fade IN (0 to 255)
  for (int dutyCycle = 0; dutyCycle <= 255; dutyCycle++) {
    ledcWrite(ledPin, dutyCycle);
    delay(5); // Adjust this delay to make the fade faster or slower
  }

  // Smoothly fade OUT (255 to 0)
  for (int dutyCycle = 255; dutyCycle >= 0; dutyCycle--) {
    ledcWrite(ledPin, dutyCycle);
    delay(5);
  }
}
