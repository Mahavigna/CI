#include <stdio.h>
#include "pico/stdlib.h"

#define FUZZY_IMPLEMENTATION
#include "../../fuzzy.h"

FUZZY_VAR(temp_low, FUZZY_SHAPE_RAMP, 1.0f, 10.0f, 15.0f, false)
FUZZY_VAR(temp_medium, FUZZY_SHAPE_TRIANGLE, 1.0f, 5.0f, 15.0f, 25.0f)
FUZZY_VAR(temp_high, FUZZY_SHAPE_RAMP, 1.0f, 15.0f, 25.0f, true)

FUZZY_VAR(humidity_low, FUZZY_SHAPE_RAMP, 1.0f, 5.0f, 10.0f, false)
FUZZY_VAR(humidity_medium, FUZZY_SHAPE_TRAPEZOID, 1.0f, 5.0f, 10.0f, 20.0f, 25.0f)
FUZZY_VAR(humidity_high, FUZZY_SHAPE_RAMP, 1.0f, 15.0f, 25.0f, true)

FUZZY_VAR(time_short, FUZZY_SHAPE_TRAPEZOID, 1.0f, 0.0f, 10.0f, 20.0f, 30.0f)
FUZZY_VAR(time_medium, FUZZY_SHAPE_TRIANGLE, 1.0f, 15.0f, 30.0f, 45.0f)
FUZZY_VAR(time_long, FUZZY_SHAPE_TRAPEZOID, 1.0f, 30.0f, 40.0f, 50.0f, 60.0f)

static float watering(float temperature, float humidity, float step) {
  fuzzy_rules_t rules;
  rules.count = 0;

  RULE(rules, "Time: Short",
       SOR(temp_low(temperature), humidity_medium(humidity)), time_short);
  RULE(rules, "Time: Medium",
       SAND(humidity_medium(humidity), temp_medium(temperature)), time_medium);
  RULE(rules, "Time: Long",
       SOR(humidity_low(humidity), temp_high(temperature)), time_long);

  return fuzzy_rules_defuzzify(&rules, 0.0f, 60.0f, step, FUZZY_DEFUZZ_COG);
}

int main(void) {
  stdio_init_all();

  // Wait until USB serial terminal connects so you don't miss the prompt
  while (!stdio_usb_connected()) {
    sleep_ms(100);
  }
  sleep_ms(500);

  while (true) {
    float temperature = 0.0f, humidity = 0.0f;

    printf("\nWater Time Fuzzy System (RP2040)\n================================\n");
    printf("Enter temperature (C) and humidity (%%) separated by space: ");

    if (scanf("%f %f", &temperature, &humidity) == 2) {
      float result = watering(temperature, humidity, 0.1f);
      printf("\nInputs -> Temp: %.2f C, Humidity: %.2f %%\n", temperature, humidity);
      printf("Watering-time COG: %.5f\n", result);
    } else {
      // Clear bad input buffer
      int c;
      while ((c = getchar()) != '\n' && c != EOF) {}
    }
  }
}
