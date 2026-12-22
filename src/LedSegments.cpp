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

#include <Arduino.h>
#if defined(ARDUINO_ARCH_ESP32)
#include "Globals.h"
#include <driver/gpio.h>
#include <esp32-hal-periman.h>
#include <esp_private/esp_gpio_reserve.h>
#if ARDUINO_USB_CDC_ON_BOOT
#include <soc/io_mux_reg.h>
#endif

#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
LedSegments LedSegments::configured;
uint64_t LedSegments::activePins = 0;
#endif

namespace {
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
constexpr uint8_t rgbMode = 1;
constexpr uint8_t lastRgbwMode = 4;
#endif

/**
 * Checks the chip's output mask and rejects reservations held by other users.
 * @param gpio candidate LED data pin
 * @param owner optional GPIO tag registered by this caller with Arduino's peripheral manager
 * @return true for an output GPIO available to the firmware
 */
bool isLedOutput(int gpio, const char *owner = nullptr) {
  if (gpio < 0 || gpio >= SOC_GPIO_PIN_COUNT || !GPIO_IS_VALID_OUTPUT_GPIO(gpio)) return false;
  if (owner && perimanGetPinBusType(gpio) == ESP32_BUS_TYPE_GPIO &&
      perimanGetPinBusExtraType(gpio) == owner) return true;
  return !esp_gpio_is_reserved(1ULL << gpio);
}

#ifdef TARGET_GLOWWORMLUCIFERINFULL
#if CONFIG_IDF_TARGET_ESP32
/**
 * Checks the fixed ESP32 RMII signals and the profile-specific PHY wiring.
 * @param gpio candidate LED data pin
 * @param profile supported RMII board configuration
 * @return true if the MAC or PHY uses the pin
 */
bool usedByRmii(int gpio, const ethernet_config &profile) {
  if (gpio == ETH_RMII_TX_EN || gpio == ETH_RMII_TX0 || gpio == ETH_RMII_TX1 ||
      gpio == ETH_RMII_RX0 || gpio == ETH_RMII_RX1_EN || gpio == ETH_RMII_CRS_DV) return true;
  if (gpio == profile.mdc || gpio == profile.mdio || gpio == profile.power) return true;
  switch (profile.clk_mode) {
    case ETH_CLOCK_GPIO16_OUT: return gpio == GPIO_NUM_16;
    case ETH_CLOCK_GPIO17_OUT: return gpio == GPIO_NUM_17;
    case ETH_CLOCK_GPIO0_IN:
    case ETH_CLOCK_GPIO0_OUT: return gpio == GPIO_NUM_0;
  }
  return false;
}
#endif

/**
 * Checks Ethernet wiring before the network stack takes ownership of the pins.
 * @param gpio candidate LED data pin
 * @param settings network settings being saved, or null for the active configuration
 * @return true if the selected Ethernet controller needs this GPIO
 */
bool usedByEthernet(int gpio, JsonObjectConst settings) {
  const int device = settings.isNull() ? ethd : settings["ethd"].as<int>();
  if (!NetManager::isEthernetDeviceSupported(device)) return false;
#if CONFIG_IDF_TARGET_ESP32
  if (device < spiStartIdx) return usedByRmii(gpio, ethernetDevices[device]);
#endif
  if (device == spiStartIdx) {
    if (settings.isNull()) return gpio == mosi || gpio == miso || gpio == sclk || gpio == cs;
    return gpio == settings["mosi"].as<int>() || gpio == settings["miso"].as<int>() ||
           gpio == settings["sclk"].as<int>() || gpio == settings["cs"].as<int>();
  }
  const auto &pins = ethernetDevicesSpi[device - spiStartIdx - 1];
  return gpio == pins.mosi_pin || gpio == pins.miso_pin || gpio == pins.sclk_sck_pin || gpio == pins.cs_pin;
}
#endif
}
#endif

/**
 * Checks output capability, peripheral ownership and board-specific pin conflicts.
 * @param pin physical LED output GPIO
 * @param owner optional Arduino GPIO tag for reusing an existing ESP32 output
 * @return false for invalid pins or pins in use by another peripheral
 */
bool LedPins::canDrive(uint8_t pin, const char *owner) {
#if defined(ARDUINO_ARCH_ESP32)
  if (!isLedOutput(pin, owner)) return false;
#if ARDUINO_USB_CDC_ON_BOOT
#if CONFIG_IDF_TARGET_ESP32S2
  if (pin == GPIO_NUM_19 || pin == GPIO_NUM_20) return false;
#elif defined(USB_INT_PHY0_DM_GPIO_NUM)
  if (pin == USB_INT_PHY0_DM_GPIO_NUM || pin == USB_INT_PHY0_DP_GPIO_NUM) return false;
#endif
#endif
#ifdef TARGET_GLOWWORMLUCIFERINFULL
  if (usedByEthernet(pin, {})) return false;
#endif
  const auto bus = perimanGetPinBusType(pin);
  return bus == ESP32_BUS_TYPE_INIT || bus == ESP32_BUS_TYPE_GPIO;
#else
  (void)owner;
  return pin < NUM_DIGITAL_PINS && !isFlashInterfacePin(pin);
#endif
}

#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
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

#if CONFIG_IDF_TARGET_ESP32 && defined(TARGET_GLOWWORMLUCIFERINFULL)
void LedSegments::writeRmiiPins(JsonArray profiles) {
  profiles.add<JsonArray>(); // Device zero disables Ethernet.
  for (int device = 1; device < spiStartIdx && NetManager::isEthernetDeviceSupported(device); ++device) {
    JsonArray pins = profiles.add<JsonArray>();
    for (int pin = 0; pin < SOC_GPIO_PIN_COUNT; ++pin) {
      if (usedByRmii(pin, ethernetDevices[device])) pins.add(pin);
    }
  }
}
#endif

bool LedSegments::selectable(int pin) {
#if ARDUINO_USB_CDC_ON_BOOT && (defined(LUCIFERIN_LCD_PARALLEL_SUPPORTED) || defined(LUCIFERIN_PARLIO_SUPPORTED))
  if (pin == USB_INT_PHY0_DM_GPIO_NUM || pin == USB_INT_PHY0_DP_GPIO_NUM) return false;
#endif
  if (!GPIO_IS_VALID_OUTPUT_GPIO(pin) || pin == relayPin || pin == sbPin || pin == ldrPin || pin == ledBuiltin) {
    return false;
  }
  return pin == gpioInUse || (activePins & (1ULL << pin)) || isLedOutput(pin);
}

bool LedSegments::valid(uint16_t ledCount, JsonObjectConst settings) const {
  if (count < 2 || count > capacity) return false;
  uint16_t next = 0;
  for (uint8_t i = 0; i < count; ++i) {
    const auto &segment = outputs[i];
    const int pin = segment.gpio;
    if (segment.start != next || segment.stop <= next || !selectable(pin)) return false;
#ifdef TARGET_GLOWWORMLUCIFERINFULL
    if (usedByEthernet(pin, settings)) return false;
#endif
    for (uint8_t j = 0; j < i; ++j) {
      if (outputs[j].gpio == pin) return false;
    }
    if (settings.isNull()) {
      if (!isLedOutput(pin)) return false;
      if (i && perimanGetPinBusType(pin) != ESP32_BUS_TYPE_INIT) return false;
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
  if (!split.valid(ledCount)) {
    Serial.println(F("Invalid LED segments, using RMT on the primary GPIO"));
    return single;
  }
  return split;
}

#endif
