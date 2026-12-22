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
#include "driver/BuiltInLedDriver.h"
#include "driver/DotStarLedDriver.h"
#include "driver/Esp8266BitBangLedDriver.h"
#include "driver/Esp8266DmaLedDriver.h"
#include "driver/Esp8266UartLedDriver.h"
#include "driver/ParallelLedDriver.h"
#include "driver/RmtLedDriver.h"

namespace {
constexpr uint32_t initRetryMs = 500;
uint32_t lastInitAttemptMs = 0;
}

/**
 * Releases DotStar synchronously or drains the active one-wire output before teardown.
 * On ESP8266, waits for bitbang reset, releases UART1 or stops I2S and
 * restores the UART0 RX function on GPIO3.
 * Clears the parallel GPIO reservations from the settings page.
 * @return false if a driver could not be released after retrying
 */
bool LedManager::cleanLEDs() {
  bool cleared = DotStarLedDriver::canShow();
  DotStarLedDriver::end();
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  const esp_err_t stopped = ParallelLedDriver::end();
  if (stopped != ESP_OK) {
    Serial.printf("%s shutdown failed: %s\n", parallelDriverName, esp_err_to_name(stopped));
    if (ParallelLedDriver::end() != ESP_OK) return false;
  }
  LedSegments::activePins = 0;
#endif
#if defined(ARDUINO_ARCH_ESP32)
  cleared |= RmtLedDriver::transferTimeUs() != 0;
  const esp_err_t rmtStopped = RmtLedDriver::end();
  if (rmtStopped != ESP_OK) {
    Serial.printf("RMT shutdown failed: %s\n", esp_err_to_name(rmtStopped));
    if (RmtLedDriver::end() != ESP_OK) return false;
  }
#endif
#if defined(ESP8266)
  cleared |= Esp8266DmaLedDriver::transferTimeUs() != 0 || Esp8266UartLedDriver::transferTimeUs() != 0 ||
             Esp8266BitBangLedDriver::transferTimeUs() != 0;
  Esp8266DmaLedDriver::end();
  Esp8266UartLedDriver::end();
  Esp8266BitBangLedDriver::end();
#endif
  if (cleared) {
    Serial.println("LEDs cleared");
  }
  return true;
}

/** Replaces the active output with a black DotStar strip, logging setup failures. */
void LedManager::initDotStar() {
  if (!cleanLEDs()) return;
  Serial.println(F("Initializing DotStar..."));
  flushSerial();
  if (!DotStarLedDriver::begin(gpioInUse, gpioClockInUse, dynamicLedNum)) {
    Serial.println(F("DotStar initialization failed, check GPIOs, LED count and free memory"));
    return;
  }
  DotStarLedDriver::show();
}

/**
 * Resizes once per count change and retries failed initialization while streaming.
 * A busy output still has a nonzero wire time. DotStar is synchronous and has
 * no fixed wire time, so its availability is checked directly.
 * @param count physical LED count received over USB, UDP or MQTT
 */
void LedManager::prepareStream(uint16_t count) {
  if (dynamicLedNum != count) {
    setNumLed(count);
    reinitLEDTriggered = true;
  }
  if (!reinitLEDTriggered) {
    if (colorMode == DOTSTAR_MODE ? DotStarLedDriver::canShow() : transferTimeUs() != 0) return;
    if (uint32_t(millis() - lastInitAttemptMs) < initRetryMs) return;
  }
  reinitLEDTriggered = false;
  initLeds();
}

/**
 * Releases the old output before checking ownership of the requested GPIOs.
 * Selects I2S on classic ESP32, LCD_CAM on S3 or PARLIO on C5, C6 and S31
 * for valid parallel layouts. Records active pins for settings readback.
 * Uses RMT for a single output or on setup failure. ESP8266 uses UART1 on
 * GPIO2, I2S with SLC DMA on GPIO3 and software output elsewhere. Logs setup failures
 * and leaves the software strip ready to retry an interrupted initial frame.
 * DotStar always uses one data and one clock pin on both platforms.
 * Records the attempt for stream retries. Aborts initialization if the previous
 * output cannot be released safely.
 */
void LedManager::initLeds() {
  lastInitAttemptMs = millis();
  if (colorMode == DOTSTAR_MODE) {
    initDotStar();
    return;
  }
  constexpr uint8_t rgbMode = 1;
  constexpr uint8_t lastRgbwMode = 4;
  if (!cleanLEDs() || colorMode < rgbMode || colorMode > lastRgbwMode) return;
  const bool rgbw = colorMode != rgbMode;
#if defined(ARDUINO_ARCH_ESP32)
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  const LedSegments segments = LedSegments::forStrip(dynamicLedNum);
  if (segments.count > 1) {
    esp_err_t result = ParallelLedDriver::begin(segments, rgbw);
    if (result == ESP_OK) result = ParallelLedDriver::show();
    if (result == ESP_OK) {
      for (uint8_t i = 0; i < segments.count; ++i) {
        LedSegments::activePins |= 1ULL << segments.outputs[i].gpio;
      }
      Serial.printf("%s: %u segments\n", parallelDriverName, segments.count);
      return;
    }
    Serial.printf("%s initialization failed: %s, using RMT\n", parallelDriverName, esp_err_to_name(result));
    if (!cleanLEDs()) return;
  }
#endif
  Serial.println(F("Initializing RMT..."));
  flushSerial();
  esp_err_t result = RmtLedDriver::begin(gpioInUse, dynamicLedNum, rgbw);
  if (result == ESP_OK) result = RmtLedDriver::show();
  if (result != ESP_OK) {
    Serial.printf("RMT initialization failed on GPIO%u: %s\n", gpioInUse, esp_err_to_name(result));
    cleanLEDs();
  }
#else
  if (gpioInUse == Esp8266DmaLedDriver::dataPin) {
    Serial.println(F("Initializing I2S DMA..."));
    flushSerial();
    if (!Esp8266DmaLedDriver::begin(dynamicLedNum, rgbw) || !Esp8266DmaLedDriver::show()) {
      Serial.println(F("I2S DMA LED initialization failed"));
      Esp8266DmaLedDriver::end();
    }
  } else if (gpioInUse == Esp8266UartLedDriver::dataPin) {
    Serial.println(F("Initializing UART1..."));
    flushSerial();
    if (!Esp8266UartLedDriver::begin(dynamicLedNum, rgbw) || !Esp8266UartLedDriver::show()) {
      Serial.println(F("UART1 LED initialization failed"));
      Esp8266UartLedDriver::end();
    }
  } else {
    Serial.println(F("Initializing bitbang..."));
    flushSerial();
    if (!Esp8266BitBangLedDriver::begin(gpioInUse, dynamicLedNum, rgbw)) {
      Serial.println(F("Bitbang LED initialization failed"));
    } else if (!Esp8266BitBangLedDriver::show()) {
      Serial.println(F("Initial bitbang frame interrupted"));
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
  const bool reinit = (newColorMode == 1) != (colorMode == 1) || (newColorMode == DOTSTAR_MODE) != (colorMode == DOTSTAR_MODE);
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
 * Preserves the status pixel's RGB byte order independently of strip settings.
 * Skips disabled and conflicting pins. ESP8266 uses its active-low digital LED.
 * @param r raw red byte
 * @param g raw green byte
 * @param b raw blue byte
 */
void LedManager::manageBuiltInLed(uint8_t r, uint8_t g, uint8_t b) {
  if (ledBuiltin == GPIO_DISABLED || ledBuiltin == gpioInUse) return;
#if defined(ARDUINO_ARCH_ESP32)
  if (ledBuiltin == relayPin || ledBuiltin == sbPin || ledBuiltin == ldrPin) return;
  if (colorMode == DOTSTAR_MODE && ledBuiltin == gpioClockInUse) return;
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (ledBuiltin < SOC_GPIO_PIN_COUNT && (LedSegments::activePins & (1ULL << ledBuiltin))) return;
#endif
  BuiltInLedDriver::show(ledBuiltin, {r, g, b});
#else
  if (LED_BUILTIN == gpioInUse || (colorMode == DOTSTAR_MODE && LED_BUILTIN == gpioClockInUse)) return;
  digitalWrite(LED_BUILTIN, (r || g || b) ? LOW : HIGH);
#endif
}
