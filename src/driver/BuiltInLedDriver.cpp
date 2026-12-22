/*
  BuiltInLedDriver.cpp - Glow Worm Luciferin for Firefly Luciferin
  All in one Bias Lighting system for PC

  Copyright © 2020 - 2026  Davide Perini

  This program is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  This program is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <https://www.gnu.org/licenses/>.
*/

#include "driver/BuiltInLedDriver.h"

#if defined(ARDUINO_ARCH_ESP32)
#include "LedSegments.h"
#include <Arduino.h>
#include <esp32-hal-periman.h>
#include <esp_cpu.h>
#include <soc/gpio_reg.h>
#include <soc/soc_caps.h>

namespace BuiltInLedDriver {
namespace {
// Arduino clears this tag when the pin changes bus. Its address identifies our GPIO.
constexpr char statusOutput[] = "Luciferin status LED";
constexpr uint32_t resetUs = 300;
constexpr uint32_t bitRate = 800000;
constexpr uint32_t zeroHighNs = 400;
constexpr uint32_t oneHighNs = 800;
constexpr uint32_t firstBit = 1u << 23;
constexpr uint32_t pinsPerBank = 32;

// Preserve the loop overhead allowance used by the previous WS2812x output.
#if CONFIG_IDF_TARGET_ESP32C3
constexpr uint32_t loopCycles = 1;
#elif CONFIG_IDF_TARGET_ESP32S3
constexpr uint32_t loopCycles = 2;
#else
constexpr uint32_t loopCycles = 4;
#endif

/**
 * Sends exactly 24 bits, most significant first, without touching other pins.
 * Only the data pulses run with interrupts masked. Unsigned subtraction handles
 * a cycle counter wrap during a pulse.
 * @param pin validated output GPIO, including the upper bank on S2, S3 and S31
 * @param rgb packed status color in transmission order
 * @param cpuMHz CPU cycles per microsecond
 */
void IRAM_ATTR __attribute__((noinline)) sendPixel(uint8_t pin, uint32_t rgb, uint32_t cpuMHz) {
  auto *set = reinterpret_cast<volatile uint32_t *>(GPIO_OUT_W1TS_REG);
  auto *clear = reinterpret_cast<volatile uint32_t *>(GPIO_OUT_W1TC_REG);
#if SOC_GPIO_PIN_COUNT > 32
  if (pin >= pinsPerBank) {
    set = reinterpret_cast<volatile uint32_t *>(GPIO_OUT1_W1TS_REG);
    clear = reinterpret_cast<volatile uint32_t *>(GPIO_OUT1_W1TC_REG);
  }
#endif
  const uint32_t mask = 1u << (pin % pinsPerBank);
  const uint32_t zeroCycles = cpuMHz * zeroHighNs / 1000 - loopCycles;
  const uint32_t oneCycles = cpuMHz * oneHighNs / 1000 - loopCycles;
  const uint32_t period = cpuMHz * 1000000 / bitRate - loopCycles;

  portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
  portENTER_CRITICAL(&mux);
  uint32_t previous = esp_cpu_get_cycle_count() - period;
  for (uint32_t bit = firstBit; bit; bit >>= 1) {
    const uint32_t highCycles = (rgb & bit) ? oneCycles : zeroCycles;
    uint32_t start;
    do {
      start = esp_cpu_get_cycle_count();
    } while (start - previous < period);
    *set = mask;
    while (esp_cpu_get_cycle_count() - start < highCycles) {}
    *clear = mask;
    previous = start;
  }
  portEXIT_CRITICAL(&mux);
}
}

/**
 * Configures the status output once and sends a frame, including black for off.
 * @param pin physical GPIO selected for the built-in LED
 * @param color raw RGB bytes in transmission order
 * @return false without transmitting if this driver cannot use or register the GPIO
 */
bool show(uint8_t pin, LedColor::Rgb color) {
  if (!LedPins::canDrive(pin, statusOutput)) return false;
  if (perimanGetPinBusExtraType(pin) != statusOutput) {
    // pinMode reserves the output in ESP-IDF, including for subsequent off frames.
    pinMode(pin, OUTPUT);
    if (perimanGetPinBusType(pin) != ESP32_BUS_TYPE_GPIO ||
        !perimanSetPinBusExtraType(pin, statusOutput)) return false;
  }
  digitalWrite(pin, LOW);
  delayMicroseconds(resetUs);
  const uint32_t rgb = (uint32_t(color.R) << 16) | (uint32_t(color.G) << 8) | color.B;
  sendPixel(pin, rgb, getCpuFrequencyMhz());
  return true;
}
} // namespace BuiltInLedDriver
#endif
