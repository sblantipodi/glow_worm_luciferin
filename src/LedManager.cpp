/*
  LedManager.cpp - Glow Worm Luciferin for Firefly Luciferin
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
#include "driver/DotStarLedDriver.h"
#include "driver/Esp8266BitBangLedDriver.h"
#include "driver/Esp8266DmaLedDriver.h"
#include "driver/Esp8266UartLedDriver.h"
#include "driver/RmtLedDriver.h"
#include "driver/ParallelLedDriver.h"

namespace {
constexpr uint8_t rgbMode = 1;
constexpr uint8_t accurateRgbwMode = 2;
constexpr uint8_t rgbwWithoutWhiteMode = 4;
}

/**
 * Polls the active output, including ESP8266 DMA completion or bitbang reset.
 * @return true when a transfer can start without waiting for a previous frame
 */
bool LedManager::canShow() const {
  if (colorMode == DOTSTAR_MODE) return DotStarLedDriver::canShow();
#if defined(ARDUINO_ARCH_ESP32)
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (LedSegments::activePins) return ParallelLedDriver::canShow();
#endif
  return RmtLedDriver::canShow();
#else
  if (gpioInUse == Esp8266DmaLedDriver::dataPin) return Esp8266DmaLedDriver::canShow();
  if (gpioInUse == Esp8266UartLedDriver::dataPin) return Esp8266UartLedDriver::canShow();
  return Esp8266BitBangLedDriver::canShow();
#endif
}

/**
 * Estimates the UDP budget for the active one-wire output. Parallel transfers
 * take as long as their longest segment. Single strips retain the reset allowance.
 * @return nominal microseconds per frame, excluding retries, or zero if inactive
 */
uint32_t LedManager::transferTimeUs() const {
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (LedSegments::activePins) return ParallelLedDriver::transferTimeUs();
#endif
#if defined(ARDUINO_ARCH_ESP32)
  return RmtLedDriver::transferTimeUs();
#else
  if (gpioInUse == Esp8266UartLedDriver::dataPin) return Esp8266UartLedDriver::transferTimeUs();
  if (gpioInUse == Esp8266DmaLedDriver::dataPin) return Esp8266DmaLedDriver::transferTimeUs();
  return Esp8266BitBangLedDriver::transferTimeUs();
#endif
}

/**
 * Submits the prepared logical strip, waiting for the previous transfer if needed.
 * DotStar finishes synchronously so UDP can measure the transfer duration.
 * ESP8266 I2S submits asynchronously and UART1 leaves the last characters queued.
 * Bitbang reports failure when all retries are interrupted.
 * @return false if the active strip is unavailable or submission fails
 */
bool LedManager::ledShow() const {
  if (colorMode == DOTSTAR_MODE) return DotStarLedDriver::show();
#if defined(ARDUINO_ARCH_ESP32)
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (LedSegments::activePins) return ParallelLedDriver::show() == ESP_OK;
#endif
  return RmtLedDriver::show() == ESP_OK;
#else
  if (gpioInUse == Esp8266DmaLedDriver::dataPin) return Esp8266DmaLedDriver::show();
  if (gpioInUse == Esp8266UartLedDriver::dataPin) return Esp8266UartLedDriver::show();
  return Esp8266BitBangLedDriver::show();
#endif
}

/**
 * Apply white balance from color temperature in Kelvin
 * (https://tannerhelland.com/2012/09/18/convert-temperature-rgb-algorithm-code.html)
 * @param rgb RGB channel
 * @return RGB channel with color correction
 */
byte *colorKtoRGB(byte *rgb) {
  float r, g, b;
  float temp = (float) whiteTempInUse - 10;
  if (temp <= 66) {
    r = 255;
    g = (float) round(99.4708025861 * log(temp) - 161.1195681661);
    if (temp <= 19) {
      b = 0;
    } else {
      b = (float) round(138.5177312231 * log((temp - 10)) - 305.0447927307);
    }
  } else {
    r = (float) round(329.698727446 * pow((temp - 60), -0.1332047592));
    g = (float) round(288.1221695283 * pow((temp - 60), -0.0755148492));
    b = 255;
  }
  rgb[0] = (uint8_t) constrain(r, 0, 255);
  rgb[1] = (uint8_t) constrain(g, 0, 255);
  rgb[2] = (uint8_t) constrain(b, 0, 255);
  return rgb;
}

/**
 * Scales one channel by the active brightness.
 * @param c channel value before correction
 * @return corrected brightness
 */
uint8_t applyBrightnessCorrection(uint8_t c) {
  if (brightness == 0) return 0;
  uint16_t v = (uint16_t)c * brightness / 255;
  return v > 255 ? 255 : (uint8_t)v;
}

uint16_t lastKelvin = 0;
byte colorCorrectionRGB[] = {0, 0, 0};

/**
 * Applies brightness and channel order, with white balance outside streaming.
 *
 * @param r red channel
 * @param g green channel
 * @param b blue channel
 * @return RGB channels in the configured strip order
 */
static LedColor::Rgb calculateRgbMode(uint8_t r, uint8_t g, uint8_t b) {
  if (whiteTempInUse != WHITE_TEMP_CORRECTION_DISABLE
    && (framerate == 0 && framerateSerial == 0)) {
    if (lastKelvin != whiteTempInUse) {
      colorKtoRGB(colorCorrectionRGB);
    }
    lastKelvin = whiteTempInUse;
    byte rgb[3];
    rgb[0] = ((uint16_t) colorCorrectionRGB[0] * r) / 255; // correct R
    rgb[1] = ((uint16_t) colorCorrectionRGB[1] * g) / 255; // correct G
    rgb[2] = ((uint16_t) colorCorrectionRGB[2] * b) / 255; // correct B
    return LedColor::orderRgb(colorOrder, applyBrightnessCorrection(rgb[0]), applyBrightnessCorrection(rgb[1]), applyBrightnessCorrection(rgb[2]));
  } else {
    return LedColor::orderRgb(colorOrder, applyBrightnessCorrection(r), applyBrightnessCorrection(g), applyBrightnessCorrection(b));
  }
}

/**
 * Computes the white channel for the selected RGBW mode and applies brightness
 * and channel order, with white balance outside streaming.
 *
 * @param r red channel
 * @param g green channel
 * @param b blue channel
 * @return RGBW channels in the configured strip order
 */
static LedColor::Rgbw calculateRgbwMode(uint8_t r, uint8_t g, uint8_t b) {
  uint8_t w;
  w = r < g ? (r < b ? r : b) : (g < b ? g : b);
  if (colorMode == accurateRgbwMode) {
    // subtract white in accurate mode
    r -= w;
    g -= w;
    b -= w;
  } else if (colorMode == rgbwWithoutWhiteMode) {
    // RGB only, turn off white led
    w = 0;
  }
  if (whiteTempInUse != WHITE_TEMP_CORRECTION_DISABLE
    && (framerate == 0 && framerateSerial == 0)) {
    if (lastKelvin != whiteTempInUse) {
      colorKtoRGB(colorCorrectionRGB);
    }
    lastKelvin = whiteTempInUse;
    byte rgb[3];
    rgb[0] = ((uint16_t) colorCorrectionRGB[0] * r) / 255; // correct R
    rgb[1] = ((uint16_t) colorCorrectionRGB[1] * g) / 255; // correct G
    rgb[2] = ((uint16_t) colorCorrectionRGB[2] * b) / 255; // correct B
    return LedColor::orderRgbw(colorOrder, applyBrightnessCorrection(rgb[0]), applyBrightnessCorrection(rgb[1]), applyBrightnessCorrection(rgb[2]), applyBrightnessCorrection(w));
  } else {
    return LedColor::orderRgbw(colorOrder, applyBrightnessCorrection(r), applyBrightnessCorrection(g), applyBrightnessCorrection(b), applyBrightnessCorrection(w));
  }
}

/**
 * Locates a writable pixel in the active one-wire buffer, separate from in-flight DMA.
 * @param index zero-based LED index across all segments
 * @param pixelSize number of ordered bytes to write
 * @return writable pixel bytes or nullptr if the output or index is unavailable
 */
static uint8_t *editablePixel(uint16_t index, size_t pixelSize) {
#if defined(ESP8266)
  if (gpioInUse == Esp8266DmaLedDriver::dataPin) return Esp8266DmaLedDriver::pixel(index, pixelSize);
  if (gpioInUse == Esp8266UartLedDriver::dataPin) return Esp8266UartLedDriver::pixel(index, pixelSize);
  return Esp8266BitBangLedDriver::pixel(index, pixelSize);
#else
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (LedSegments::activePins) return ParallelLedDriver::pixel(index);
#endif
  return RmtLedDriver::pixel(index, pixelSize);
#endif
}

/**
 * Applies color corrections once and writes the editable buffer of the active output,
 * including the RGB bytes of a DotStar pixel.
 * Ignores unavailable pixels, unsupported modes and indices outside the strip.
 * @param index zero-based LED index across all segments
 * @param rToOrder uncorrected red channel
 * @param gToOrder uncorrected green channel
 * @param bToOrder uncorrected blue channel
 */
void LedManager::setPixelColor(uint16_t index, uint8_t rToOrder, uint8_t gToOrder, uint8_t bToOrder) const {
  if (index >= dynamicLedNum) return;
  if (colorMode == rgbMode || colorMode == DOTSTAR_MODE) {
    const auto rgb = calculateRgbMode(rToOrder, gToOrder, bToOrder);
    if (colorMode == DOTSTAR_MODE) {
      DotStarLedDriver::setPixel(index, rgb);
      return;
    }
    if (uint8_t *pixel = editablePixel(index, sizeof(rgb))) LedColor::write(pixel, rgb);
  } else if (colorMode >= accurateRgbwMode && colorMode <= rgbwWithoutWhiteMode) {
    const auto rgbw = calculateRgbwMode(rToOrder, gToOrder, bToOrder);
    if (uint8_t *pixel = editablePixel(index, sizeof(rgbw))) LedColor::write(pixel, rgbw);
  }
}

LedColor::Rgb LedManager::getPixelColor(uint16_t index) const {
  if (index >= dynamicLedNum) return {};
  if (colorMode == DOTSTAR_MODE) return DotStarLedDriver::getPixel(index);
#if defined(ARDUINO_ARCH_ESP32)
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (LedSegments::activePins) {
    const uint8_t *pixel = ParallelLedDriver::pixel(index);
    if (!pixel) return {};
    if (colorMode == rgbMode) return LedColor::readRgb(pixel);
    return LedColor::toRgb(LedColor::readRgbw(pixel));
  }
#endif
  return RmtLedDriver::getPixel(index);
#else
  if (gpioInUse == Esp8266DmaLedDriver::dataPin) return Esp8266DmaLedDriver::getPixel(index);
  if (gpioInUse == Esp8266UartLedDriver::dataPin) return Esp8266UartLedDriver::getPixel(index);
  return Esp8266BitBangLedDriver::getPixel(index);
#endif
}

/**
 * Forces the solid effect for a black command so the next effect frame cannot relight the strip.
 * @param inR red channel
 * @param inG green channel
 * @param inB blue channel
 */
static void forceSolidForBlack(uint8_t inR, uint8_t inG, uint8_t inB) {
  if (inR == 0 && inG == 0 && inB == 0) {
    effect = Effect::solid;
  }
}

/**
 * Set led strip color
 * Side effect: a black (0,0,0) command also forces the solid effect (see forceSolidForBlack).
 * @param inR red color
 * @param inG green color
 * @param inB blu color
 */
void LedManager::setColor(uint8_t inR, uint8_t inG, uint8_t inB) {
  forceSolidForBlack(inR, inG, inB);
  setColorNoSolid(inR, inG, inB);
}

/**
 * Interpolates and displays the next due solid color, clearing the transition flags at the end.
 */
void LedManager::updateTransition() {
  if (!transitioning) return;
  uint32_t elapsed = millis() - transitionStartTime;
  uint32_t step = (elapsed * (uint32_t) totalSteps) / transitionDurationMs;
  if (step >= totalSteps) {
    ledManager.currentColor = ledManager.endColor;
    for (int i = 0; i < ledManager.dynamicLedNum; i++) {
      ledManager.setPixelColor(i, currentColor.R, currentColor.G, currentColor.B);
    }
    ledManager.ledShow();
    ledManager.startColor = ledManager.endColor;
    temporaryDisableImprove = transitioning = false;
    return;
  }
  if (step <= currentStep) return; // next step not due yet
  currentStep = (uint16_t) step;
  float ratio = (float) currentStep / (float) (totalSteps - 1);
  currentColor = LedColor::blend(startColor, endColor, ratio);
  for (int i = 0; i < ledManager.dynamicLedNum; i++) {
    ledManager.setPixelColor(i, currentColor.R, currentColor.G, currentColor.B);
  }
  ledManager.ledShow();
}

/**
 * Starts a solid transition or fills the strip without changing the selected effect.
 * Streaming owns the strip while active and ignores this request.
 * @param inR red channel
 * @param inG green channel
 * @param inB blue channel
 */
void LedManager::setColorNoSolid(uint8_t inR, uint8_t inG, uint8_t inB) {
  if (effect != Effect::GlowWorm && effect != Effect::GlowWormWifi) {
      if (effect != Effect::solid) {
        for (int i = 0; i < ledManager.dynamicLedNum; i++) {
          ledManager.setPixelColor(i, inR, inG, inB);
        }
        ledManager.ledShow();
      } else {
        if (ledManager.transitioning) {
          ledManager.startColor = ledManager.currentColor;
        }
        ledManager.endColor = {inR, inG, inB};
        ledManager.currentStep = 0;
        ledManager.transitionStartTime = millis();
        temporaryDisableImprove = ledManager.transitioning = true;
      }
  }
  // Log only when not streaming: while Firefly Luciferin streams frames this line
  // would print on every color call and flood the serial (same "not streaming" idiom as
  // calculateRgbMode()/calculateRgbwMode())
  if (framerate == 0 && framerateSerial == 0) {
    Serial.print("\n");
    Serial.print(F("Setting LEDs: "));
    Serial.print(F("r: "));
    Serial.print(inR);
    Serial.print(F(", g: "));
    Serial.print(inG);
    Serial.print(F(", b: "));
    Serial.println(inB);
  }
}

/**
 * Set led strip color
 * @param inR red color
 * @param inG green color
 * @param inB blu color
 */
void LedManager::setColorLoop(uint8_t inR, uint8_t inG, uint8_t inB) {
  forceSolidForBlack(inR, inG, inB);
  if (effect != Effect::GlowWorm && effect != Effect::GlowWormWifi) {
    for (int i = 0; i < ledManager.dynamicLedNum; i++) {
      ledManager.setPixelColor(i, inR, inG, inB);
    }
    ledManager.ledShow();
  }
  delay(DELAY_10);
}
