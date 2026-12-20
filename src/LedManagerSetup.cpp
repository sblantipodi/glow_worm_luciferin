/*
  LedManagerSetup.cpp - Glow Worm Luciferin for Firefly Luciferin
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

#include "LedManager.h"
#include "../include/ParallelLedDriver.h"
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
#include <esp32-hal-periman.h>
#endif

/**
 * Releases the previous output and clears its GPIO reservations from the settings page.
 * @return false if the parallel driver could not be released after retrying
 */
bool LedManager::cleanLEDs() {
  boolean cleared = false;
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  const esp_err_t stopped = ParallelLedDriver::end();
  if (stopped != ESP_OK) {
    Serial.printf("%s shutdown failed: %s\n", parallelDriverName, esp_err_to_name(stopped));
    if (ParallelLedDriver::end() != ESP_OK) return false;
  }
  LedSegments::activePins = 0;
#endif
#if defined(ARDUINO_ARCH_ESP32)
  if (ledsEsp32 != NULL) {
    while (!ledsEsp32->CanShow()) { yield(); }
    cleared = true;
    delete ledsEsp32;
    ledsEsp32 = NULL;
  } else if (ledsEsp32Rgbw != NULL) {
    while (!ledsEsp32Rgbw->CanShow()) { yield(); }
    cleared = true;
    delete ledsEsp32Rgbw;
    ledsEsp32Rgbw = NULL;
  } else if (ledsEsp32DotStar != NULL) {
    while (!ledsEsp32DotStar->CanShow()) { yield(); }
    cleared = true;
    delete ledsEsp32DotStar;
    ledsEsp32DotStar = NULL;
  }
#endif
#if defined(ESP8266)
  if (ledsDma != nullptr) {
    while (!ledsDma->CanShow()) { yield(); }
    cleared = true;
    delete ledsDma;
    ledsDma = nullptr;
  } else if (ledsDmaRgbw != nullptr) {
    while (!ledsDmaRgbw->CanShow()) { yield(); }
    cleared = true;
    delete ledsDmaRgbw;
    ledsDmaRgbw = nullptr;
  } else if (ledsUart != nullptr) {
    while (!ledsUart->CanShow()) { yield(); }
    cleared = true;
    delete ledsUart;
    ledsUart = nullptr;
  } else if (ledsUartRgbw != nullptr) {
    while (!ledsUartRgbw->CanShow()) { yield(); }
    cleared = true;
    delete ledsUartRgbw;
    ledsUartRgbw = nullptr;
  } else if (ledsStandard != nullptr) {
    while (!ledsStandard->CanShow()) { yield(); }
    cleared = true;
    delete ledsStandard;
    ledsStandard = nullptr;
  } else if (ledsStandardRgbw != nullptr) {
    while (!ledsStandardRgbw->CanShow()) { yield(); }
    cleared = true;
    delete ledsStandardRgbw;
    ledsStandardRgbw = nullptr;
  } else if (ledsDotStar != nullptr) {
    while (!ledsDotStar->CanShow()) { yield(); }
    cleared = true;
    delete ledsDotStar;
    ledsDotStar = nullptr;
  }
#endif
  if (cleared) {
    Serial.println("LEDs cleared");
  }
  return true;
}

/**
 * Init led strip. No hardware, ALL GPIO, yes serial read/write
 */
void LedManager::initStandard() {
#if defined(ESP8266)
  cleanLEDs();
  ledsStandard = new NeoPixelBus<NeoRgbFeature, NeoEsp8266BitBangWs2812xMethod >(dynamicLedNum, gpioInUse); // and recreate with new count
  if (ledsStandard == nullptr) {
    Serial.println(F("OUT OF MEMORY"));
  }
  Serial.println();
  Serial.println(F("Initializing..."));
  flushSerial();
  ledsStandard->Begin();
  ledsStandard->Show();
#endif
}

/**
 * Init led strip RGBW. No hardware, ALL GPIO, yes serial read/write
 */
void LedManager::initStandardRgbw() {
#if defined(ESP8266)
  cleanLEDs();
  ledsStandardRgbw = new NeoPixelBus<NeoRgbwFeature, NeoEsp8266BitBangSk6812Method >(dynamicLedNum, gpioInUse); // and recreate with new count
  if (ledsStandardRgbw == nullptr) {
    Serial.println(F("OUT OF MEMORY"));
  }
  Serial.println();
  Serial.println(F("Initializing..."));

  flushSerial();
  ledsStandardRgbw->Begin();
  ledsStandardRgbw->Show();
#endif
}

/**
 * Replaces the ESP8266 output with an RGB strip driven by UART on GPIO2.
 */
void LedManager::initUart() {
#if defined(ESP8266)
  cleanLEDs();
  ledsUart = new NeoPixelBus<NeoRgbFeature, NeoEsp8266Uart1800KbpsMethod>(dynamicLedNum, 2); // and recreate with new count
  if (ledsUart == nullptr) {
    Serial.println(F("OUT OF MEMORY"));
  }
  Serial.println();
  Serial.println(F("Initializing..."));
  flushSerial();
  ledsUart->Begin();
  ledsUart->Show();
#endif
}

/**
 * Init led strip RGBW. Hardware UART, GPIO2, yes serial read/write
 */
void LedManager::initUartRgbw() {
#if defined(ESP8266)
  cleanLEDs();
  ledsUartRgbw = new NeoPixelBus<NeoRgbwFeature, NeoEsp8266Uart1Sk6812Method>(dynamicLedNum, 2); // and recreate with new count
  if (ledsUartRgbw == nullptr) {
    Serial.println(F("OUT OF MEMORY"));
  }
  Serial.println();
  Serial.println(F("Initializing..."));
  flushSerial();
  ledsUartRgbw->Begin();
  ledsUartRgbw->Show();
#endif
}

/**
 * Init led strip RGB. Hardware DMA, GPIO3, no serial read, yes serial write
 */
void LedManager::initDma() {
#if defined(ESP8266)
  cleanLEDs();
  ledsDma = new NeoPixelBus<NeoRgbFeature, Neo800KbpsMethod >(dynamicLedNum, 3); // and recreate with new count
  if (ledsDma == nullptr) {
    Serial.println(F("OUT OF MEMORY"));
  }
  Serial.println();
  Serial.println(F("Initializing..."));
  flushSerial();
  ledsDma->Begin();
  ledsDma->Show();
#endif
}

/**
 * Init led strip RGB. DotStar
 */
void LedManager::initDotStar() {
#if defined(ESP8266)
  cleanLEDs();
  ledsDotStar = new NeoPixelBus<DotStarRgbFeature, DotStarMethod>(dynamicLedNum, gpioClockInUse, gpioInUse); // and recreate with new count
  if (ledsDotStar == nullptr) {
    Serial.println(F("OUT OF MEMORY"));
  }
  Serial.println();
  Serial.println(F("Initializing..."));
  flushSerial();
  ledsDotStar->Begin();
  ledsDotStar->Show();
#endif
}

/**
 * Init led strip RGBW. Hardware DMA, GPIO3, no serial read, yes serial write
 */
void LedManager::initDmaRgbw() {
#if defined(ESP8266)
  cleanLEDs();
  ledsDmaRgbw = new NeoPixelBus<NeoRgbwFeature, NeoSk6812Method>(dynamicLedNum, 3); // and recreate with new count
  if (ledsDmaRgbw == nullptr) {
    Serial.println(F("OUT OF MEMORY"));
  }
  Serial.println();
  Serial.println(F("Initializing..."));
  flushSerial();
  ledsDmaRgbw->Begin();
  ledsDmaRgbw->Show();
#endif
}

/**
 * Releases the previous output and initializes one WS2812x strip on RMT.
 * Leaves the output unavailable on allocation or teardown failure.
 */
void LedManager::initEsp32() {
#if defined(ARDUINO_ARCH_ESP32)
  if (!cleanLEDs()) return;
  ledsEsp32 = new NeoPixelBus<NeoRgbFeature, NeoWs2812xMethod>(dynamicLedNum, gpioInUse); // and recreate with new count
  if (ledsEsp32 == NULL) {
    Serial.println(F("OUT OF MEMORY"));
  } else {
    Serial.println();
    Serial.println(F("Initializing..."));
    flushSerial();
    ledsEsp32->Begin();
    ledsEsp32->Show();
  }
#endif
}

/**
 * Releases the previous output and initializes DotStar on its data and clock pins.
 * Leaves the output unavailable on allocation or teardown failure.
 */
void LedManager::initEsp32DotStar() {
#if defined(ARDUINO_ARCH_ESP32)
  if (!cleanLEDs()) return;
  ledsEsp32DotStar = new NeoPixelBus<DotStarRgbFeature, DotStarMethod>(dynamicLedNum, gpioClockInUse, gpioInUse); // and recreate with new count
  if (ledsEsp32DotStar == NULL) {
    Serial.println(F("OUT OF MEMORY"));
  } else {
    Serial.println();
    Serial.println(F("Initializing..."));
    flushSerial();
    ledsEsp32DotStar->Begin();
    ledsEsp32DotStar->Show();
  }
#endif
}

/**
 * Releases the previous output and initializes one SK6812 strip on RMT.
 * Leaves the output unavailable on allocation or teardown failure.
 */
void LedManager::initEsp32Rgbw() {
#if defined(ARDUINO_ARCH_ESP32)
  if (!cleanLEDs()) return;
  ledsEsp32Rgbw = new NeoPixelBus<NeoRgbwFeature, NeoSk6812Method>(dynamicLedNum, gpioInUse); // and recreate with new count
  if (ledsEsp32Rgbw == NULL) {
    Serial.println(F("OUT OF MEMORY"));
  } else {
    Serial.println();
    Serial.println(F("Initializing..."));
    flushSerial();
    ledsEsp32Rgbw->Begin();
    ledsEsp32Rgbw->Show();
  }
#endif
}

/**
 * Releases the old output before checking ownership of the requested GPIOs.
 * Selects I2S on classic ESP32, LCD_CAM on S3 or PARLIO on C5, C6 and S31
 * for valid parallel layouts. Records active pins for settings readback.
 * Uses RMT for a single output or on setup failure. DotStar keeps its clock pin.
 * Aborts initialization if the previous output cannot be released safely.
 */
void LedManager::initLeds() {
#if defined(ARDUINO_ARCH_ESP32)
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  // IDF reserves the RMT pin while the channel is alive. NeoPixelBus also
  // leaves data and clock pins registered as GPIO inputs on destruction.
  static uint8_t previousData = GPIO_DISABLED;
  static uint8_t previousClock = GPIO_DISABLED;
  if (LedSegments::configured.count > 1) {
    if (!cleanLEDs()) return;
    for (uint8_t pin : {previousData, previousClock}) {
      if (pin != GPIO_DISABLED && perimanGetPinBusType(pin) == ESP32_BUS_TYPE_GPIO) perimanClearPinBus(pin);
    }
    previousData = previousClock = GPIO_DISABLED;
  }
  const LedSegments segments = LedSegments::forStrip(dynamicLedNum);
  if (segments.count > 1) {
    esp_err_t result = ParallelLedDriver::begin(segments, colorMode != 1);
    if (result == ESP_OK) result = ParallelLedDriver::show();
    if (result == ESP_OK) {
      for (uint8_t i = 0; i < segments.count; ++i) {
        LedSegments::activePins |= 1ULL << segments.outputs[i].gpio;
      }
      Serial.printf("%s: %u segments\n", parallelDriverName, segments.count);
      return;
    }
    Serial.printf("%s initialization failed: %s, using RMT\n", parallelDriverName, esp_err_to_name(result));
  }
#endif
  switch (colorMode) {
    case 1:
      initEsp32();
      break;
    case 2:
    case 3:
    case 4:
      initEsp32Rgbw();
      break;
    case 5:
      initEsp32DotStar();
      break;
  }
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (ledsEsp32 || ledsEsp32Rgbw || ledsEsp32DotStar) previousData = gpioInUse;
  if (ledsEsp32DotStar) previousClock = gpioClockInUse;
#endif
#else
  if (gpioInUse == 3) {
      switch (colorMode) {
        case 1:
          initDma();
          break;
        case 2:
        case 3:
        case 4:
          initDmaRgbw();
          break;
        case 5:
          initDotStar();
      }
    } else if (gpioInUse == 2) {
      switch (colorMode) {
        case 1:
          initUart();
          break;
        case 2:
        case 3:
        case 4:
          initUartRgbw();
          break;
        case 5:
          initDotStar();
      }
    } else {
      switch (colorMode) {
        case 1:
          initStandard();
          break;
        case 2:
        case 3:
        case 4:
          initStandardRgbw();
          break;
        case 5:
          initDotStar();
      }
    }
#endif
}

/**
 * Finishes UART transmission before LED reinitialization on ESP8266 and
 * classic ESP32 while preserving queued RX bytes. Other targets skip the
 * flush, which can block on native USB CDC.
 */
void LedManager::flushSerial() {
#if defined(ESP8266)
  Serial.flush();
#elif CONFIG_IDF_TARGET_ESP32
  Serial.flush(true);
#endif
}

/**
 * Persists the requested color mode in LittleFS.
 * @param colorModeToUse mode received from Firefly Luciferin
 */
void LedManager::setColorMode(int colorModeToUse) {
  Serial.println("CHANGING COLOR MODE");
  JsonDocument colorModeDoc;
  colorModeDoc[COLOR_MODE_PARAM] = colorModeToUse;
  BootstrapManager::writeToLittleFS(colorModeDoc, COLOR_MODE_FILENAME);
  delay(20);
}

/**
 * Persists the requested channel order in LittleFS.
 * @param colorOrderToUse channel order received from Firefly Luciferin
 */
void LedManager::setColorOrder(int colorOrderToUse) {
  Serial.println("CHANGING COLOR MODE");
  JsonDocument colorOrderDoc;
  colorOrderDoc[COLOR_ORDER_PARAM] = colorOrderToUse;
  BootstrapManager::writeToLittleFS(colorOrderDoc, COLOR_ORDER_FILENAME);
  delay(20);
}

/**
 * Restarts the LDR sampling interval and saves the sensor settings in LittleFS.
 * @param ldrEnabledToSet LDR enabled or disabled
 * @param ldrTurnOffToSet Turn off LEDs before LDR readings
 * @param ldrIntervalToSet Interval between readings
 * @param minLdr min brightness when using LDR
 */
void LedManager::setLdr(boolean ldrEnabledToSet, boolean ldrTurnOffToSet, uint8_t ldrIntervalToSet, uint8_t minLdr) {
  Serial.println(F("CHANGING LDR"));
  previousMillisLDR = 0;
  JsonDocument ldrDoc;
  ldrDoc[LDR_PARAM] = ldrEnabledToSet;
  ldrDoc[LDR_TO_PARAM] = ldrTurnOffToSet;
  ldrDoc[LDR_INTER_PARAM] = ldrIntervalToSet;
  ldrDoc[MIN_LDR_PARAM] = minLdr;
  BootstrapManager::writeToLittleFS(ldrDoc, LDR_FILENAME);
  delay(20);
}


/**
 * Stores the sensor calibration in LittleFS.
 * @param maxLdr maximum reading or -1 to clear calibration
 */
void LedManager::setLdr(int maxLdr) {
  Serial.println(F("CHANGING LDR"));
  JsonDocument ldrDoc;
  ldrDoc[MAX_LDR_PARAM] = maxLdr;
  BootstrapManager::writeToLittleFS(ldrDoc, LDR_CAL_FILENAME);
  delay(20);
}

/**
 * Saves auxiliary pin assignments in LittleFS and requests a safe restart.
 * @param relayPinParam relay GPIO
 * @param sbPinParam smart button GPIO
 * @param ldrPinParam light sensor GPIO
 * @param relInv whether the relay logic is inverted
 * @param ledBuiltin built-in LED GPIO
 */
void LedManager::setPins(uint8_t relayPinParam, uint8_t sbPinParam, uint8_t ldrPinParam, bool relInv, uint8_t ledBuiltin) {
  Serial.println(F("CHANGING PINs"));
  JsonDocument ldrDoc;
  ldrDoc[RELAY_PIN_PARAM] = relayPinParam;
  ldrDoc[SB_PIN_PARAM] = sbPinParam;
  ldrDoc[LDR_PIN_PARAM] = ldrPinParam;
  ldrDoc[RELAY_INV_PARAM] = relInv;
  ldrDoc[LED_BUILTIN_PARAM] = ledBuiltin;
  BootstrapManager::writeToLittleFS(ldrDoc, PIN_FILENAME);
  delay(200);
  Helpers::safeRestart();
}

/**
 * Persists the requested color mode and rebuilds the output when switching
 * between RGB, RGBW and DotStar. RGBW variants share the same wire format.
 * @param newColorMode Glow Worm color mode from the serial configuration
 */
void LedManager::setColorModeInit(uint8_t newColorMode) {
  if (colorMode != newColorMode) {
    setColorMode(newColorMode);
  }
  const bool reinit = (newColorMode == 1) != (colorMode == 1) || (newColorMode == 5) != (colorMode == 5);
  colorMode = newColorMode;
  if (reinit) {
    initLeds();
  }
}

/**
 * Persists a changed channel order and reinitializes the strip.
 * @param newColorOrder requested channel order
 */
void LedManager::setColorOrderInit(uint8_t newColorOrder) {
  if (colorOrder != newColorOrder) {
    setColorOrder(newColorOrder);
    initLeds();
  }
  colorOrder = newColorOrder;
}

/**
 * Updates the logical strip length and saves it in LittleFS.
 * @param numLedFromLuciferin LED count received from Firefly Luciferin
 */
void LedManager::setNumLed(int numLedFromLuciferin) {
  ledManager.dynamicLedNum = numLedFromLuciferin;
  JsonDocument numLedDoc;
  numLedDoc[LED_NUM_PARAM] = ledManager.dynamicLedNum;
  BootstrapManager::writeToLittleFS(numLedDoc, LED_NUM_FILENAME);
  delay(20);
}

/**
 * Updates the active white temperature and saves it in LittleFS.
 * @param wt white temperature setting
 */
void LedManager::setWhiteTemp(int wt) {
  Serial.println(F("CHANGING WHITE TEMP"));
  whiteTempInUse = wt;
  JsonDocument whiteTempDoc;
  whiteTempDoc[WHITE_TEMP_PARAM] = wt;
  BootstrapManager::writeToLittleFS(whiteTempDoc, WHITE_TEMP_FILENAME);
  delay(20);
}

/**
 * Manage built in LED in GRB color order
 * @param r red
 * @param g green
 * @param b blu
 */
void LedManager::manageBuiltInLed(uint8_t r, uint8_t g, uint8_t b) {
#if !defined(false)
  if (ledBuiltin != GPIO_DISABLED) {
    if (ledBuiltin != gpioInUse) {
#if defined(ARDUINO_ARCH_ESP32)
      int values[4];
      bool gpioIsUsedForEth = false;
      if (ethd > 0 && ethd < spiStartIdx) {
        values[0] = ethernetDevices[ethd].address;
        values[1] = ethernetDevices[ethd].mdc;
        values[2] = ethernetDevices[ethd].mdio;
        values[3] = ethernetDevices[ethd].power;
      } else if (ethd == spiStartIdx) {
        values[0] = miso;
        values[1] = mosi;
        values[2] = sclk;
        values[3] = cs;
      } else if (ethd > spiStartIdx) {
        int deviceNumber = ethd - spiStartIdx - 1;
        values[0] = ethernetDevicesSpi[deviceNumber].cs_pin;
        values[1] = ethernetDevicesSpi[deviceNumber].sclk_sck_pin;
        values[2] = ethernetDevicesSpi[deviceNumber].miso_pin;
        values[3] = ethernetDevicesSpi[deviceNumber].mosi_pin;
      }
      for (int i = 0; i < 4; i++) {
        if (values[i] == ledBuiltin) {
          gpioIsUsedForEth = true;
          break;
        }
      }
      if (!gpioIsUsedForEth) {
        if (!ledManager.builtInLed) {
          ledManager.builtInLed = new NeoPixelBus<NeoRgbFeature, NeoEsp32BitBangWs2812xMethod>(1, ledBuiltin);
          ledManager.builtInLed->Begin();
        }
        ledManager.builtInLed->SetPixelColor(0, RgbColor(r, g, b));
        ledManager.builtInLed->Show();
      }
#else
      if (r > 0 || g > 0 || b > 0) {
        digitalWrite(LED_BUILTIN, LOW);
      } else {
        digitalWrite(LED_BUILTIN, HIGH);
      }
#endif
    }
  }
#endif
}
