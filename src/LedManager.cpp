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
#include "../include/ParallelLedDriver.h"

/**
 * Polls the active strip or parallel segments independently of the status LED.
 * @return true when a transfer can start without waiting for a previous frame
 */
bool LedManager::canShow() const {
#if defined(ARDUINO_ARCH_ESP32)
  if (ledsEsp32) return ledsEsp32->CanShow();
  if (ledsEsp32Rgbw) return ledsEsp32Rgbw->CanShow();
  if (ledsEsp32DotStar) return ledsEsp32DotStar->CanShow();
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  return ParallelLedDriver::canShow();
#else
  return false;
#endif
#else
  if (ledsDma) return ledsDma->CanShow();
  if (ledsDmaRgbw) return ledsDmaRgbw->CanShow();
  if (ledsUart) return ledsUart->CanShow();
  if (ledsUartRgbw) return ledsUartRgbw->CanShow();
  if (ledsStandard) return ledsStandard->CanShow();
  if (ledsStandardRgbw) return ledsStandardRgbw->CanShow();
  return ledsDotStar && ledsDotStar->CanShow();
#endif
}

/**
 * Estimates the wire time for the current one-wire output. Parallel transfers
 * take as long as their longest segment, including the shared reset.
 * @return microseconds per frame for WS2812x or SK6812
 */
uint32_t LedManager::transferTimeUs() const {
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  const uint32_t parallelUs = ParallelLedDriver::transferTimeUs();
  if (parallelUs) return parallelUs;
#endif
  constexpr uint32_t rgbPixelUs = 30;
  constexpr uint32_t rgbwPixelUs = 40;
  constexpr uint32_t rgbResetUs = 300;
  constexpr uint32_t rgbwResetUs = 80;
  return colorMode == 1 ? rgbPixelUs * dynamicLedNum + rgbResetUs : rgbwPixelUs * dynamicLedNum + rgbwResetUs;
}

/**
 * Submits the prepared logical strip, waiting for the previous transfer if needed.
 * @return false if no ESP32 output is available or parallel submission fails
 */
bool LedManager::ledShow() const {
#if defined(ARDUINO_ARCH_ESP32)
  if (ledsEsp32) {
    ledsEsp32->Show();
  } else if (ledsEsp32Rgbw) {
    ledsEsp32Rgbw->Show();
  } else if (ledsEsp32DotStar) {
    ledsEsp32DotStar->Show();
  } else {
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
    return ParallelLedDriver::show() == ESP_OK;
#else
    return false;
#endif
  }
#else
  if (gpioInUse == 3) {
    switch (colorMode) {
      case 1:
        ledsDma->Show();
        break;
      case 2:
      case 3:
      case 4:
        ledsDmaRgbw->Show();
        break;
      case 5:
        ledsDotStar->Show();
    }
  } else if (gpioInUse == 2) {
    switch (colorMode) {
      case 1:
        ledsUart->Show();
        break;
      case 2:
      case 3:
      case 4:
        ledsUartRgbw->Show();
        break;
      case 5:
        ledsDotStar->Show();
    }
  } else {
    switch (colorMode) {
      case 1:
        ledsStandard->Show();
        break;
      case 2:
      case 3:
      case 4:
        ledsStandardRgbw->Show();
        break;
      case 5:
        ledsDotStar->Show();
    }
  }
#endif
  return true;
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

/**
 * Set color order for RGB
 * @param r color channel
 * @param g color channel
 * @param b color channel
 * @return rgb
 */
RgbColor setColorOrder(uint8_t r, uint8_t g, uint8_t b) {
  switch (colorOrder) {
    case 1: return RgbColor(g, r, b);
    case 2: return RgbColor(r, g, b);
    case 3: return RgbColor(b, g, r);
    case 4: return RgbColor(b, r, g);
    case 5: return RgbColor(r, b, g);
    case 6: return RgbColor(g, b, r);
    default: return RgbColor(r, g, b);
  }
}

/**
 * Set color order for RGBW
 * @param r color channel
 * @param g color channel
 * @param b color channel
 * @param w color channel
 * @return rgb
 */
RgbwColor setColorOrderWhite(uint8_t r, uint8_t g, uint8_t b, uint8_t w) {
  switch (colorOrder) {
    case 1: return RgbwColor(g, r, b, w);
    case 2: return RgbwColor(r, g, b, w);
    case 3: return RgbwColor(b, g, r, w);
    case 4: return RgbwColor(b, r, g, w);
    case 5: return RgbwColor(r, b, g, w);
    case 6: return RgbwColor(g, b, r, w);
    // Swap white channel g, r, b, w
    case 7: return RgbwColor(g, r, w, b);
    case 8: return RgbwColor(g, w, b, r);
    case 9: return RgbwColor(w, r, b, g);
    // Swap white channel r, g, b, w
    case 10: return RgbwColor(r, g, w, b);
    case 11: return RgbwColor(r, w, b, g);
    case 12: return RgbwColor(w, g, b, r);
    // Swap white channel b, g, r, w
    case 13: return RgbwColor(b, g, w, r);
    case 14: return RgbwColor(b, w, r, g);
    case 15: return RgbwColor(w, g, r, b);
    // Swap white channel b, r, g, w
    case 16: return RgbwColor(b, r, w, g);
    case 17: return RgbwColor(b, w, g, r);
    case 18: return RgbwColor(w, r, g, b);
    // Swap white channel r, b, g, w
    case 19: return RgbwColor(r, b, w, g);
    case 20: return RgbwColor(r, w, g, b);
    case 21: return RgbwColor(w, b, g, r);
    // Swap white channel g, b, r, w
    case 22: return RgbwColor(g, b, w, r);
    case 23: return RgbwColor(g, w, r, b);
    case 24: return RgbwColor(w, b, r, g);
    default: return RgbwColor(r, g, b, w);
  }
}

uint16_t lastKelvin = 0;
byte colorCorrectionRGB[] = {0, 0, 0};

/**
 * Applies brightness and channel order, with white balance outside streaming.
 *
 * @param r red channel
 * @param g green channel
 * @param b blue channel
 * @return RGB color
 */
RgbColor calculateRgbMode(uint8_t r, uint8_t g, uint8_t b) {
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
    return setColorOrder(applyBrightnessCorrection(rgb[0]), applyBrightnessCorrection(rgb[1]), applyBrightnessCorrection(rgb[2]));
  } else {
    return setColorOrder(applyBrightnessCorrection(r), applyBrightnessCorrection(g), applyBrightnessCorrection(b));
  }
}

/**
 * Computes the white channel for the selected RGBW mode and applies brightness
 * and channel order, with white balance outside streaming.
 *
 * @param r red channel
 * @param g green channel
 * @param b blue channel
 * @return RGBW color
 */
RgbwColor calculateRgbwMode(uint8_t r, uint8_t g, uint8_t b) {
  uint8_t w;
  w = r < g ? (r < b ? r : b) : (g < b ? g : b);
  if (colorMode == 2) {
    // subtract white in accurate mode
    r -= w;
    g -= w;
    b -= w;
  } else if (colorMode == 4) {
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
    return setColorOrderWhite(applyBrightnessCorrection(rgb[0]), applyBrightnessCorrection(rgb[1]), applyBrightnessCorrection(rgb[2]), applyBrightnessCorrection(w));
  } else {
    return setColorOrderWhite(applyBrightnessCorrection(r), applyBrightnessCorrection(g), applyBrightnessCorrection(b), applyBrightnessCorrection(w));
  }
}

/**
 * Applies the current color corrections and writes a logical pixel to the
 * active strip buffer. Ignores indices outside the strip.
 * @param index zero-based LED index across all segments
 * @param rToOrder red channel
 * @param gToOrder green channel
 * @param bToOrder blue channel
 */
void LedManager::setPixelColor(uint16_t index, uint8_t rToOrder, uint8_t gToOrder, uint8_t bToOrder) const {
  if (index >= dynamicLedNum) {
    return;
  }
  RgbColor rgbColor;
  RgbwColor rgbwColor;
  switch (colorMode) {
    case 1:
      rgbColor = calculateRgbMode(rToOrder, gToOrder, bToOrder);
      break;
    case 2:
    case 3:
    case 4:
      rgbwColor = calculateRgbwMode(rToOrder, gToOrder, bToOrder);
      break;
    case 5:
      rgbColor = calculateRgbMode(rToOrder, gToOrder, bToOrder);
      break;
    default:
      return;
  }
#if defined(ARDUINO_ARCH_ESP32)
  if (ledsEsp32) {
    ledsEsp32->SetPixelColor(index, rgbColor);
  } else if (ledsEsp32Rgbw) {
    ledsEsp32Rgbw->SetPixelColor(index, rgbwColor);
  } else if (ledsEsp32DotStar) {
    ledsEsp32DotStar->SetPixelColor(index, rgbColor);
  }
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  else if (uint8_t *pixel = ParallelLedDriver::pixel(index)) {
    if (colorMode == 1) NeoRgbFeature::applyPixelColor(pixel, 0, rgbColor);
    else NeoRgbwFeature::applyPixelColor(pixel, 0, rgbwColor);
  }
#endif
#else
  if (gpioInUse == 3) {
    switch (colorMode) {
      case 1:
        ledsDma->SetPixelColor(index, rgbColor); break;
      case 2:
      case 3:
      case 4:
        ledsDmaRgbw->SetPixelColor(index, rgbwColor); break;
      case 5:
        ledsDotStar->SetPixelColor(index, rgbColor); break;
    }
  } else if (gpioInUse == 2) {
    switch (colorMode) {
      case 1:
        ledsUart->SetPixelColor(index, rgbColor); break;
      case 2:
      case 3:
      case 4:
        ledsUartRgbw->SetPixelColor(index, rgbwColor); break;
      case 5:
        ledsDotStar->SetPixelColor(index, rgbColor); break;
    }
  } else {
    switch (colorMode) {
      case 1:
        ledsStandard->SetPixelColor(index, rgbColor); break;
        break;
      case 2:
      case 3:
      case 4:
        ledsStandardRgbw->SetPixelColor(index, rgbwColor); break;
        break;
      case 5:
        ledsDotStar->SetPixelColor(index, rgbColor); break;
    }
  }
#endif
}

/**
 * Removes the stored white contribution from the three color channels.
 * @param colorRGBW pixel read from the RGBW buffer
 * @return RGB values clamped at zero
 */
RgbColor convertRgbwToRgb(RgbwColor colorRGBW) {
  uint8_t red = max(0, colorRGBW.R - colorRGBW.W);
  uint8_t green = max(0, colorRGBW.G - colorRGBW.W);
  uint8_t blue = max(0, colorRGBW.B - colorRGBW.W);
  return RgbColor(red, green, blue);
}

/**
 * Reads the current editable color for effects, including during DMA.
 * @param index zero-based LED index across all segments
 * @return the stored color converted to RGB, or black for an unavailable pixel
 */
RgbColor LedManager::getPixelColor(uint16_t index) const {
  if (index >= dynamicLedNum) return RgbColor(0, 0, 0);
#if defined(ARDUINO_ARCH_ESP32)
  if (ledsEsp32) return ledsEsp32->GetPixelColor(index);
  if (ledsEsp32Rgbw) return convertRgbwToRgb(ledsEsp32Rgbw->GetPixelColor(index));
  if (ledsEsp32DotStar) return ledsEsp32DotStar->GetPixelColor(index);
#ifdef LUCIFERIN_PARALLEL_LED_SUPPORTED
  if (const uint8_t *pixel = ParallelLedDriver::pixel(index)) {
    if (colorMode == 1) return NeoRgbFeature::retrievePixelColor(pixel, 0);
    return convertRgbwToRgb(NeoRgbwFeature::retrievePixelColor(pixel, 0));
  }
#endif
#else
  if (gpioInUse == 3) {
    switch (colorMode) {
      case 1:
        return ledsDma->GetPixelColor(index);
      case 2:
      case 3:
      case 4:
        return convertRgbwToRgb(ledsDmaRgbw->GetPixelColor(index));
      case 5:
        return ledsDotStar->GetPixelColor(index);
    }
  } else if (gpioInUse == 2) {
    switch (colorMode) {
      case 1:
        return ledsUart->GetPixelColor(index);
      case 2:
      case 3:
      case 4:
        return convertRgbwToRgb(ledsUartRgbw->GetPixelColor(index));
      case 5:
        return ledsDotStar->GetPixelColor(index);
    }
  } else {
    switch (colorMode) {
      case 1:
        return ledsStandard->GetPixelColor(index);
      case 2:
      case 3:
      case 4:
        return convertRgbwToRgb(ledsStandardRgbw->GetPixelColor(index));
      case 5:
        return ledsDotStar->GetPixelColor(index);
    }
  }
#endif
  return RgbColor(0,0,0);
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
 * Displays the next due blend step and clears the transition flags at the end.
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
  currentColor = RgbColor::LinearBlend(startColor, endColor, ratio);
  for (int i = 0; i < ledManager.dynamicLedNum; i++) {
    ledManager.setPixelColor(i, currentColor.R, currentColor.G, currentColor.B);
  }
  ledManager.ledShow();
}

/**
 * Set led strip color
 * @param inR red color
 * @param inG green color
 * @param inB blu color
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
        ledManager.endColor = RgbColor(inR, inG, inB);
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
