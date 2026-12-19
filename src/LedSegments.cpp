/*
  LedSegments.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "LedSegments.h"

#ifdef LUCIFERIN_PARLIO_SUPPORTED
#include "Globals.h"
#include <driver/gpio.h>
#include <esp32-hal-periman.h>
#include <esp_private/esp_gpio_reserve.h>

LedSegments LedSegments::configured;

namespace {
constexpr uint8_t rgbMode = 1;
constexpr uint8_t lastRgbwMode = 4;

/**
 * Checks the chip's output mask before forming the bit mask for reserved pins.
 * @param gpio candidate LED data pin
 * @return true for an output GPIO available to the firmware
 */
bool isLedOutput(int gpio) {
  return GPIO_IS_VALID_OUTPUT_GPIO(gpio) && !esp_gpio_is_reserved(1ULL << gpio);
}

#ifdef TARGET_GLOWWORMLUCIFERINFULL
/**
 * Checks SPI Ethernet pins even before the network stack takes ownership.
 * @param gpio proposed second data output
 * @return true if the configured Ethernet controller needs this GPIO
 */
bool usedByEthernet(uint8_t gpio) {
  if (ethd < spiStartIdx) return false;
  if (ethd == spiStartIdx) return gpio == mosi || gpio == miso || gpio == sclk || gpio == cs;
  constexpr int spiPresetCount = 2;
  const int preset = ethd - spiStartIdx - 1;
  if (preset >= spiPresetCount) return false;
  const auto &pins = ethernetDevicesSpi[preset];
  return gpio == pins.mosi_pin || gpio == pins.miso_pin || gpio == pins.sclk_sck_pin || gpio == pins.cs_pin;
}
#endif
}

bool LedSegments::read(JsonVariantConst rows) {
  LedSegments layout;
  if (!rows.isNull() && (!rows.is<JsonArrayConst>() || rows.size() >= capacity)) return false;
  for (JsonObjectConst row : rows.as<JsonArrayConst>()) {
    if (!row["gpio"].is<uint8_t>()) return false;
    const uint8_t gpio = row["gpio"];
    if (gpio == GPIO_DISABLED) continue;
    if (!row["start"].is<uint16_t>() || !row["stop"].is<uint16_t>()) return false;
    const uint16_t start = row["start"];
    const uint16_t stop = row["stop"];
    if (!start || start >= stop) return false;
    if (layout.count == 1) layout.outputs[0].stop = start;
    if (layout.outputs[layout.count - 1].stop != start) return false;
    layout.outputs[layout.count++] = {gpio, start, stop};
  }
  *this = layout;
  return true;
}

void LedSegments::write(JsonDocument &settings) const {
  JsonArray rows = settings[settingsKey].to<JsonArray>();
  for (uint8_t i = 1; i < count; ++i) {
    JsonObject row = rows.add<JsonObject>();
    row["gpio"] = outputs[i].gpio;
    row["start"] = outputs[i].start;
    row["stop"] = outputs[i].stop;
  }
}

bool LedSegments::selectable(int pin) {
  return GPIO_IS_VALID_OUTPUT_GPIO(pin) && (pin == gpioInUse || isLedOutput(pin)) &&
         pin != relayPin && pin != sbPin && pin != ldrPin && pin != ledBuiltin;
}

bool LedSegments::valid(uint16_t ledCount, bool checkOwnership) const {
  if (count < 2 || count > capacity) return false;
  uint16_t next = 0;
  for (uint8_t i = 0; i < count; ++i) {
    const auto &segment = outputs[i];
    const int pin = segment.gpio;
    if (segment.start != next || segment.stop <= next || !selectable(pin)) return false;
    for (uint8_t j = 0; j < i; ++j) {
      if (outputs[j].gpio == pin) return false;
    }
    if (checkOwnership) {
      if (!isLedOutput(pin)) return false;
      if (i && perimanGetPinBusType(pin) != ESP32_BUS_TYPE_INIT) return false;
#ifdef TARGET_GLOWWORMLUCIFERINFULL
      if (usedByEthernet(pin)) return false;
#endif
    }
    next = segment.stop;
  }
  return next == ledCount;
}

LedSegments LedSegments::forStrip(uint16_t ledCount) {
  LedSegments single;
  single.outputs[0] = {gpioInUse, 0, ledCount};
  if (configured.count == 1 || colorMode < rgbMode || colorMode > lastRgbwMode) return single;
  LedSegments split = configured;
  split.outputs[0].gpio = gpioInUse;
  if (!split.valid(ledCount, true)) {
    Serial.println(F("Invalid LED segments, using RMT on the primary GPIO"));
    return single;
  }
  return split;
}

#endif
